#include "ESPNow.h"
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>

namespace
{
  constexpr uint8_t CHANNEL = 1;
  constexpr uint32_t HEARTBEAT_MS = 500;
  constexpr uint32_t CANDIDATE_TIMEOUT_MS = 2000;
  constexpr uint32_t DISCONNECT_MS = 5000;
  constexpr uint32_t MIN_CONNECTED_MS = 3000;
  constexpr uint8_t REQUIRED_HEARTBEATS = 3;
  constexpr uint32_t MAGIC = 0x50434C50UL;
  constexpr uint8_t VERSION = 2; // Both clips must run this protocol.
  constexpr uint8_t TYPE_HEARTBEAT = 1;
  const uint8_t BROADCAST[6] = {255, 255, 255, 255, 255, 255};
  struct __attribute__((packed)) Message
  {
    uint32_t magic;
    uint8_t version;
    uint8_t type;
    uint32_t sequence;
    uint8_t acknowledgedPeer[6]; // Zero until a peer has been heard.
  };
  struct ReceiveEvent
  {
    uint8_t source[6];
    uint8_t acknowledgedPeer[6];
    uint32_t sequence;
  };
  QueueHandle_t receiveQueue = nullptr;
  uint8_t localMac[6] = {};
  uint8_t peerMac[6] = {};
  bool initialized = false;
  bool paired = false;
  bool connected = false;
  uint8_t consecutive = 0;
  uint32_t lastSent = 0, lastReceived = 0, connectedSince = 0, lastStatus = 0, seq = 0;
  uint32_t txErrors = 0, rxValid = 0, rxOther = 0, rxQueueDrops = 0;
  uint32_t lastPeerAcknowledged = 0;
  bool peerAcknowledged = false;

  void printMac(const uint8_t *mac)
  {
    Serial.printf("%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  }
  void resetPeer()
  {
    paired = false;
    connected = false;
    consecutive = 0;
    peerAcknowledged = false;
    lastPeerAcknowledged = 0;
    memset(peerMac, 0, sizeof(peerMac));
  }
  void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len)
  {
    if (!info || !info->src_addr || !data || !receiveQueue || len != (int)sizeof(Message))
      return;
    Message msg;
    memcpy(&msg, data, sizeof(msg));
    if (msg.magic != MAGIC || msg.version != VERSION || msg.type != TYPE_HEARTBEAT)
      return;
    ReceiveEvent event = {};
    memcpy(event.source, info->src_addr, 6);
    memcpy(event.acknowledgedPeer, msg.acknowledgedPeer, 6);
    event.sequence = msg.sequence;
    if (xQueueSend(receiveQueue, &event, 0) != pdTRUE)
      ++rxQueueDrops;
  }
}

bool espNowBegin()
{
  if (initialized)
    return true;
  if (!WiFi.mode(WIFI_STA))
  {
    Serial.println("ESP-NOW: WiFi STA failed");
    return false;
  }
  WiFi.setSleep(false);
  if (esp_wifi_get_mac(WIFI_IF_STA, localMac) != ESP_OK)
  {
    Serial.println("ESP-NOW: MAC read failed");
    return false;
  }
  Serial.print("ESP-NOW local STA MAC: ");
  printMac(localMac);
  Serial.println();
  esp_err_t err = esp_wifi_set_channel(CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (err != ESP_OK)
  {
    Serial.printf("ESP-NOW: set channel failed: %d\n", (int)err);
    return false;
  }
  err = esp_now_init();
  if (err != ESP_OK)
  {
    Serial.printf("ESP-NOW: init failed: %d\n", (int)err);
    return false;
  }
  receiveQueue = xQueueCreate(32, sizeof(ReceiveEvent));
  if (!receiveQueue)
  {
    esp_now_deinit();
    return false;
  }
  err = esp_now_register_recv_cb(onReceive);
  if (err != ESP_OK)
  {
    Serial.printf("ESP-NOW: receive callback failed: %d\n", (int)err);
    vQueueDelete(receiveQueue);
    receiveQueue = nullptr;
    esp_now_deinit();
    return false;
  }
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = CHANNEL;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  err = esp_now_add_peer(&peer);
  if (err != ESP_OK)
  {
    Serial.printf("ESP-NOW: broadcast peer failed: %d\n", (int)err);
    esp_now_deinit();
    vQueueDelete(receiveQueue);
    receiveQueue = nullptr;
    return false;
  }
  initialized = true;
  lastSent = millis() - HEARTBEAT_MS;
  Serial.println("ESP-NOW READY: friendship protocol v2, channel 1, 500ms heartbeat");
  return true;
}

void espNowUpdate()
{
  if (!initialized)
    return;
  ReceiveEvent event;
  while (xQueueReceive(receiveQueue, &event, 0) == pdTRUE)
  {
    if (memcmp(event.source, localMac, 6) == 0)
      continue;
    ++rxValid;
    const uint32_t receivedAt = millis();
    if (paired && memcmp(event.source, peerMac, 6) != 0)
    {
      ++rxOther;
      continue;
    }
    if (!paired)
    {
      memcpy(peerMac, event.source, 6);
      paired = true;
      consecutive = 0;
      peerAcknowledged = false;
      Serial.print("ESP-NOW candidate: ");
      printMac(peerMac);
      Serial.println();
    }
    if ((uint32_t)(receivedAt - lastReceived) > CANDIDATE_TIMEOUT_MS)
    {
      consecutive = 0;
      peerAcknowledged = false;
    }
    lastReceived = receivedAt;
    if (consecutive < REQUIRED_HEARTBEATS)
      ++consecutive;
    if (memcmp(event.acknowledgedPeer, localMac, 6) == 0)
    {
      peerAcknowledged = true;
      lastPeerAcknowledged = receivedAt;
    }
    // Only enter friendship once we have received repeated packets AND the peer
    // explicitly confirms that it has heard our broadcasts.
    if (!connected && consecutive >= REQUIRED_HEARTBEATS && peerAcknowledged && (uint32_t)(receivedAt - lastPeerAcknowledged) <= CANDIDATE_TIMEOUT_MS)
    {
      connected = true;
      connectedSince = receivedAt;
      Serial.println("FRIEND CONNECTED! (bidirectional confirmed)");
    }
  }

  const uint32_t now = millis();
  if (paired && !connected && (uint32_t)(now - lastReceived) > CANDIDATE_TIMEOUT_MS)
  {
    Serial.println("ESP-NOW candidate expired");
    resetPeer();
  }
  if (connected && (uint32_t)(now - lastReceived) > DISCONNECT_MS && (uint32_t)(now - connectedSince) >= MIN_CONNECTED_MS)
  {
    Serial.println("FRIEND DISCONNECTED! Peer heartbeat timeout");
    resetPeer();
  }
  if ((uint32_t)(now - lastSent) >= HEARTBEAT_MS)
  {
    lastSent = now;
    Message msg = {};
    msg.magic = MAGIC;
    msg.version = VERSION;
    msg.type = TYPE_HEARTBEAT;
    msg.sequence = ++seq;
    if (paired)
      memcpy(msg.acknowledgedPeer, peerMac, 6);
    esp_err_t err = esp_now_send(BROADCAST, reinterpret_cast<const uint8_t *>(&msg), sizeof(msg));
    if (err != ESP_OK)
    {
      ++txErrors;
      if (txErrors <= 5 || txErrors % 20 == 0)
        Serial.printf("ESP-NOW send error: %d\n", (int)err);
    }
  }
  if ((uint32_t)(now - lastStatus) >= 10000)
  {
    lastStatus = now;
    uint8_t primary = 0;
    wifi_second_chan_t secondary = WIFI_SECOND_CHAN_NONE;
    esp_wifi_get_channel(&primary, &secondary);
    Serial.printf("ESP-NOW status: %s, tx=%lu, rx=%lu, other=%lu, sendErrors=%lu, queueDrops=%lu, channel=%u, age=%lums, confirmations=%u, peerAck=%u\n",
                  connected ? "FRIEND" : (paired ? "CANDIDATE" : "SOLO"),
                  (unsigned long)seq, (unsigned long)rxValid, (unsigned long)rxOther,
                  (unsigned long)txErrors, (unsigned long)rxQueueDrops, primary,
                  paired ? (unsigned long)(now - lastReceived) : 0UL, consecutive,
                  peerAcknowledged ? 1U : 0U);
  }
}

bool espNowFriendConnected()
{
  return connected;
}
const uint8_t *espNowPeerMac()
{
  return paired ? peerMac : nullptr;
}
