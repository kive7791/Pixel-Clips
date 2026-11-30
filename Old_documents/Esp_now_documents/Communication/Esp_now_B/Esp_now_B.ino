// For some reason, you have to enable USB CDC On Boot
// Board A(Screen) (ESP32-S3): 1c:db:d4:7b:51:54
// Board B (esp32): 28:05:a5:e1:ea:d4

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>

// ===== CONFIGURATION =====

// Replace with the OTHER MAC address.
// If uploading to A then replace with B.
uint8_t PEER_MAC[6] = {
  0x1c, 0xdb, 0xd4, 0x7b, 0x51, 0x54
};

const uint8_t CHANNEL = 1;

const unsigned long HEARTBEAT_MS = 2000;
const unsigned long TIMEOUT_MS = 7000;

// ===================================
// MESSAGE STRUCTURE
// ===================================

struct __attribute__((packed)) PixelMessage {
  uint8_t type;
  uint32_t sequence;
};

const uint8_t MSG_HEARTBEAT = 1;

// ===================================
// STATE
// ===================================

QueueHandle_t receiveQueue;

bool friendConnected = false;

unsigned long lastSendTime = 0;
unsigned long lastReceiveTime = 0;

uint32_t sequenceNumber = 0;

struct ReceivedEvent {
  uint8_t sourceMAC[6];
  int length;
  uint8_t type;
  uint32_t sequence;
  bool valid;
};

// ===================================
// MAC ADDRESS PRINTING
// ===================================

void printMAC(const uint8_t *mac) {
  for (int i = 0; i < 6; i++) {
    if (i > 0) Serial.print(":");
    Serial.printf("%02X", mac[i]);
  }
}

// ===================================
// RECEIVES CALLBACK
// ===================================

void onReceive(
  const esp_now_recv_info_t *info,
  const uint8_t *data,
  int len) {
  if (info == nullptr || data == nullptr) {
    return;
  }

  ReceivedEvent event = {};

  memcpy(
    event.sourceMAC,
    info->src_addr,
    6);

  event.length = len;

  if (len == sizeof(PixelMessage)) {
    PixelMessage message;
    memcpy(&message, data, sizeof(message));

    event.type = message.type;
    event.sequence = message.sequence;
    event.valid = true;
  }

  // Queue the event for the main loop.
  // DO NOT print or update the display here.
  xQueueSend(receiveQueue, &event, 0);
}

// ===================================
// SEND CALLBACK
// ===================================

volatile uint32_t sendSuccessCount = 0;
volatile uint32_t sendFailureCount = 0;

// Arduino-ESP32 3.x / ESP-IDF 5.x
void onSend(
  const wifi_tx_info_t *info,
  esp_now_send_status_t status) {
  if (status == ESP_NOW_SEND_SUCCESS) {
    sendSuccessCount++;
  } else {
    sendFailureCount++;
  }
}

// ===================================
// SEND HEARTBEAT
// ===================================

void sendHeartbeat() {
  PixelMessage message = {};

  message.type = MSG_HEARTBEAT;
  message.sequence = ++sequenceNumber;

  esp_err_t result = esp_now_send(
    PEER_MAC,
    (uint8_t *)&message,
    sizeof(message));

  Serial.printf(
    "TX heartbeat #%lu | Queue result: %d\n",
    (unsigned long)message.sequence,
    (int)result);
}

// ===================================
// SETUP -> DEBUG
// ===================================

void setup() {
  Serial.begin(115200);
  delay(2000);

  Serial.println();
  Serial.println("==========================");
  Serial.println("PIXEL CLIPS ESP-NOW DEBUG");
  Serial.println("==========================");

  if (!WiFi.mode(WIFI_STA)) {
    Serial.println("ERROR: Wi-Fi mode failed");
    return;
  }

  uint8_t myMAC[6] = {};

  esp_err_t macResult =
    esp_wifi_get_mac(WIFI_IF_STA, myMAC);

  Serial.printf(
    "MAC read result: %d\n",
    (int)macResult);

  Serial.print("My Wi-Fi STA MAC: ");
  printMAC(myMAC);
  Serial.println();

  Serial.print("Expected peer MAC: ");
  printMAC(PEER_MAC);
  Serial.println();

  esp_err_t channelResult =
    esp_wifi_set_channel(
      CHANNEL,
      WIFI_SECOND_CHAN_NONE);

  Serial.printf(
    "Set channel result: %d\n",
    (int)channelResult);

  uint8_t actualChannel = 0;
  wifi_second_chan_t secondChannel;

  esp_wifi_get_channel(
    &actualChannel,
    &secondChannel);

  Serial.printf(
    "Actual Wi-Fi channel: %u\n",
    actualChannel);

  if (channelResult != ESP_OK || actualChannel != CHANNEL) {
    Serial.println("ERROR: Channel setup failed");
    return;
  }

  if (esp_now_init() != ESP_OK) {
    Serial.println("ERROR: ESP-NOW init failed");
    return;
  }

  receiveQueue = xQueueCreate(
    16,
    sizeof(ReceivedEvent));

  if (receiveQueue == nullptr) {
    Serial.println("ERROR: Queue creation failed");
    return;
  }

  esp_now_register_recv_cb(onReceive);
  esp_now_register_send_cb(onSend);

  esp_now_peer_info_t peer = {};

  memcpy(peer.peer_addr, PEER_MAC, 6);

  peer.channel = CHANNEL;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;

  esp_err_t peerResult =
    esp_now_add_peer(&peer);

  Serial.printf(
    "Add peer result: %d\n",
    (int)peerResult);

  if (peerResult != ESP_OK) {
    Serial.println("ERROR: Peer registration failed");
    return;
  }

  Serial.println("ESP-NOW READY");
}

// ===================================
// MAIN LOOP
// ===================================

void loop() {
  unsigned long now = millis();

  // Send heartbeat.
  if (now - lastSendTime >= HEARTBEAT_MS) {
    lastSendTime = now;
    sendHeartbeat();
  }

  static unsigned long lastStatusPrint = 0;

  if (millis() - lastStatusPrint >= 5000) {
    lastStatusPrint = millis();

    Serial.printf(
      "TX Success: %lu | TX Failure: %lu\n",
      (unsigned long)sendSuccessCount,
      (unsigned long)sendFailureCount);
  }

  // Process incoming events.
  ReceivedEvent event;

  while (receiveQueue != nullptr && xQueueReceive(receiveQueue, &event, 0) == pdTRUE) {

    Serial.print("RX from ");
    printMAC(event.sourceMAC);

    Serial.printf(
      " | Length: %d\n",
      event.length);

    if (!event.valid) {
      Serial.println("Rejected: Wrong packet size");
      continue;
    }

    if (memcmp(
          event.sourceMAC,
          PEER_MAC,
          6)
        != 0) {
      Serial.println("Rejected: Wrong sender MAC");
      continue;
    }

    if (event.type != MSG_HEARTBEAT) {
      Serial.println("Rejected: Wrong message type");
      continue;
    }

    Serial.printf(
      "Valid heartbeat #%lu\n",
      (unsigned long)event.sequence);

    lastReceiveTime = millis();

    if (!friendConnected) {
      friendConnected = true;
      Serial.println("FRIEND CONNECTED!");
    }
  }

  // Check the timeout using a fresh timestamp.
  unsigned long timeoutCheckTime = millis();

  if (friendConnected && timeoutCheckTime - lastReceiveTime > TIMEOUT_MS) {

    friendConnected = false;

    Serial.println("FRIEND DISCONNECTED!");
  }

  delay(10);
}

/*
Why did board B disconnect and reconnect briefly 
Valid heartbeat #181
FRIEND CONNECTED!
FRIEND DISCONNECTED!
Valid heartbeat #182
FRIEND CONNECTED!

Timing issue in the connection-state logic 
if (friendConnected && now - lastReceiveTime > TIMEOUT_MS) {

    friendConnected = false;

    Serial.println("FRIEND DISCONNECTED!");
  }

replaced with:
  unsigned long timeoutCheckTime = millis();

  if (friendConnected &&
      timeoutCheckTime - lastReceiveTime > TIMEOUT_MS) {

    friendConnected = false;

    Serial.println("FRIEND DISCONNECTED!");
  }

It's a problem with unsigned integers. When lastrecievetime is a little later than "now", the arugument would be very large.

False disconnect/reconnect fixed.

*/