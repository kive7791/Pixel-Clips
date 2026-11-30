
#include "TaskBLE.h"
#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <string.h>
#include <stdlib.h>

namespace
{

  constexpr char SVC[] =
      "6e400001-b5a3-f393-e0a9-e50e24dcca9e";

  constexpr char BLE_RX_UUID[] =
      "6e400002-b5a3-f393-e0a9-e50e24dcca9e";

  constexpr char BLE_TX_UUID[] =
      "6e400003-b5a3-f393-e0a9-e50e24dcca9e";

  constexpr uint8_t MAX_TASKS = 12;

  struct Task
  {
    uint32_t id;
    bool done;
    char text[31];
  };

  Task active[MAX_TASKS] = {};
  Task staging[MAX_TASKS] = {};

  uint32_t displayRevision = 0;

  uint8_t count = 0;
  uint8_t stageCount = 0;
  uint8_t page = 0;

  bool visible = false;
  bool stagingOpen = false;

  BLECharacteristic *notifyChar = nullptr;
  volatile bool bleConnected = false;

  char incoming[96] = {};
  size_t incomingLen = 0;

  QueueHandle_t lineQueue = nullptr;

  struct Line
  {
    char data[96];
  };

  // --------------------------------------------------
  // Process complete commands received from website
  // --------------------------------------------------

  void processLine(const char *line)
  {

    Serial.print("[TASK] Processing: ");
    Serial.println(line);

    // Start a new task list
    if (!strcmp(line, "CLR"))
    {

      Serial.println("[TASK] CLR received");
      Serial.println("[TASK] Clearing staging list");

      stageCount = 0;
      stagingOpen = true;

      return;
    }

    // Finish synchronization
    if (!strcmp(line, "END"))
    {

      Serial.println("[TASK] END received");

      if (stagingOpen)
      {

        memcpy(active, staging, sizeof(active));

        count = stageCount;
        page = 0;
        stagingOpen = false;
        ++displayRevision; // New committed list: redraw tasks once.

        Serial.println("[TASK] Synchronization complete");

        Serial.printf(
            "[TASK] Stored tasks: %u\n",
            count);

        // Print all stored tasks
        for (uint8_t i = 0; i < count; ++i)
        {

          Serial.printf(
              "[TASK] %u: ID=%lu Done=%u Text=%s\n",
              i,
              (unsigned long)active[i].id,
              active[i].done ? 1 : 0,
              active[i].text);
        }
      }
      else
      {

        Serial.println(
            "[TASK] WARNING: END received without CLR");
      }

      return;
    }

    // Validate ADD command
    if (strncmp(line, "ADD|", 4) != 0)
    {

      Serial.println("[TASK] Unknown command");
      return;
    }

    if (!stagingOpen)
    {

      Serial.println(
          "[TASK] ERROR: ADD received before CLR");

      return;
    }

    if (stageCount >= MAX_TASKS)
    {

      Serial.println(
          "[TASK] ERROR: Maximum task count reached");

      return;
    }

    // Parse ADD|id|done|text
    const char *p = line + 4;

    char *end = nullptr;

    unsigned long id = strtoul(p, &end, 10);

    if (end == p || *end != '|')
    {

      Serial.println(
          "[TASK] ERROR: Invalid task ID");

      return;
    }

    p = end + 1;

    if ((p[0] != '0' && p[0] != '1') || p[1] != '|')
    {

      Serial.println(
          "[TASK] ERROR: Invalid done field");

      return;
    }

    Task &t = staging[stageCount++];

    t.id = id;
    t.done = p[0] == '1';

    strncpy(t.text, p + 2, 30);
    t.text[30] = '\0';

    Serial.println("[TASK] ADD received");

    Serial.printf(
        "[TASK] Added: ID=%lu Done=%u Text=%s\n",
        (unsigned long)t.id,
        t.done ? 1 : 0,
        t.text);

    Serial.printf(
        "[TASK] Staging count: %u\n",
        stageCount);
  }

  // --------------------------------------------------
  // BLE connection callbacks
  // --------------------------------------------------

  class ServerCallbacks : public BLEServerCallbacks
  {

    void onConnect(BLEServer *) override
    {

      bleConnected = true;

      Serial.println("[BLE] Client connected");
      Serial.println("Task BLE connected");
    }

    void onDisconnect(BLEServer *server) override
    {

      bleConnected = false;

      incomingLen = 0;
      stagingOpen = false;

      Serial.println("[BLE] Client disconnected");

      server->getAdvertising()->start();

      Serial.println("[BLE] Advertising restarted");
    }
  };

  // --------------------------------------------------
  // BLE receive callback
  // --------------------------------------------------

  class RxCallbacks : public BLECharacteristicCallbacks
  {

    void onWrite(BLECharacteristic *characteristic) override
    {

      String data = characteristic->getValue();

      Serial.print("[BLE RX] Chunk: ");
      Serial.println(data);

      Serial.printf(
          "[BLE RX] Chunk length: %u\n",
          (unsigned int)data.length());

      for (size_t i = 0; i < data.length(); ++i)
      {

        char ch = data[i];

        if (ch == '\n')
        {

          incoming[incomingLen] = '\0';

          Serial.print("[BLE RX] Complete line: ");
          Serial.println(incoming);

          if (lineQueue)
          {

            Line line = {};

            memcpy(
                line.data,
                incoming,
                incomingLen + 1);

            if (xQueueSend(
                    lineQueue,
                    &line,
                    0) == pdTRUE)
            {

              Serial.println(
                  "[BLE RX] Command queued");
            }
            else
            {

              Serial.println(
                  "[BLE RX] ERROR: Queue full");
            }
          }

          incomingLen = 0;
        }
        else if (ch == '\r')
        {

          // Ignore carriage returns
        }
        else if (incomingLen < sizeof(incoming) - 1)
        {

          incoming[incomingLen++] = ch;
        }
        else
        {

          Serial.println(
              "[BLE RX] ERROR: Buffer overflow");

          incomingLen = 0;
        }
      }
    }
  };

} // namespace

// --------------------------------------------------
// Initialize BLE
// --------------------------------------------------

void taskBleBegin()
{

  lineQueue = xQueueCreate(20, sizeof(Line));

  if (!lineQueue)
  {

    Serial.println(
        "[BLE] ERROR: Queue allocation failed");

    return;
  }

  BLEDevice::init("Pixel Clips Tasks");

  BLEServer *server =
      BLEDevice::createServer();

  server->setCallbacks(
      new ServerCallbacks());

  BLEService *service =
      server->createService(SVC);

  BLECharacteristic *rx =
      service->createCharacteristic(
          BLE_RX_UUID,
          BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);

  // CRITICAL FIX:
  // Register the receive callback.
  rx->setCallbacks(new RxCallbacks());

  notifyChar =
      service->createCharacteristic(
          BLE_TX_UUID,
          BLECharacteristic::PROPERTY_NOTIFY);

  notifyChar->addDescriptor(
      new BLE2902());

  service->start();

  BLEAdvertising *advertising =
      BLEDevice::getAdvertising();

  advertising->addServiceUUID(SVC);
  advertising->setScanResponse(true);
  advertising->start();

  Serial.println(
      "[BLE] RX callback registered");

  Serial.println(
      "[BLE] Advertising started");

  Serial.println(
      "Task BLE ready: Pixel Clips Tasks");
}

// --------------------------------------------------
// Process queued BLE commands
// --------------------------------------------------

void taskBleUpdate()
{

  if (!lineQueue)
    return;

  Line line;

  for (int i = 0;
       i < 8 && xQueueReceive(lineQueue, &line, 0) == pdTRUE;
       ++i)
  {

    processLine(line.data);
  }
}

// --------------------------------------------------
// Task display controls
// --------------------------------------------------

bool taskViewVisible()
{
  return visible;
}

void taskToggleView()
{

  visible = !visible;
  page = 0;

  Serial.printf(
      "Task screen: %s\n",
      visible ? "OPEN" : "CLOSED");

  Serial.printf(
      "[TASK] Current stored tasks: %u\n",
      count);

  Serial.printf(
      "[BLE] Connected: %s\n",
      bleConnected ? "YES" : "NO");

  if (visible && bleConnected && notifyChar)
  {

    notifyChar->setValue("REQ\n");
    notifyChar->notify();

    Serial.println(
        "[BLE TX] REQ sent to website");
  }
}

void taskNextPage()
{
  if (count)
  {
    const uint8_t next = (page + 1) % ((count + 4) / 5);
    if (next != page)
    {
      page = next;
      ++displayRevision;
      Serial.printf("[TASK] Page changed: %u\n", page);
    }
  }
}

uint8_t taskCount()
{
  return count;
}

uint8_t taskDoneCount()
{

  uint8_t n = 0;

  for (uint8_t i = 0; i < count; ++i)
  {

    if (active[i].done)
    {
      ++n;
    }
  }

  return n;
}

uint8_t taskPage()
{
  return page;
}

const char *taskText(uint8_t i)
{

  return i < count ? active[i].text : "";
}

bool taskIsDone(uint8_t i)
{

  return i < count && active[i].done;
}

uint32_t taskDisplayRevision()
{
  return displayRevision;
}
