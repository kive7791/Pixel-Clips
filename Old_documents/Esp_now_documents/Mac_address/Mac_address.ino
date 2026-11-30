// Finding the MAC address (identification)
// Don't think I had to do this as it is output in the output model, but im keeping it.

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_mac.h>

void printMAC(const char *label, uint8_t *mac) {
  Serial.printf(
    "%s: %02X:%02X:%02X:%02X:%02X:%02X\n",
    label,
    mac[0], mac[1], mac[2],
    mac[3], mac[4], mac[5]
  );
}

void setup() {
  Serial.begin(115200);
  delay(2000);

  Serial.println("\n=== ESP32 MAC DIAGNOSTIC ===");

  uint8_t mac[6] = {};

  // Read factory base MAC from eFuse
  esp_err_t result = esp_efuse_mac_get_default(mac);

  Serial.printf("eFuse result: %d\n", (int)result);

  if (result == ESP_OK) {
    printMAC("Factory base MAC", mac);
  }

  // Initialize Wi-Fi
  bool wifiOK = WiFi.mode(WIFI_STA);

  Serial.printf(
    "WiFi.mode success: %s\n",
    wifiOK ? "YES" : "NO"
  );

  delay(500);

  // Read station MAC directly from Wi-Fi driver
  memset(mac, 0, sizeof(mac));

  result = esp_wifi_get_mac(WIFI_IF_STA, mac);

  Serial.printf(
    "Wi-Fi MAC result: %d\n",
    (int)result
  );

  if (result == ESP_OK) {
    printMAC("Wi-Fi Station MAC", mac);
  }

  // Compare Arduino wrapper
  Serial.print("WiFi.macAddress(): ");
  Serial.println(WiFi.macAddress());
}

void loop() {
}
