/*
  ESP8266 Barrier Key Cloner

  This project uses an ESP8266 with an RXB6 433MHz receiver and a generic 433MHz transmitter
  to record and playback barrier/gate remote control signals.

  It hosts a web interface to manage the recorded keys.

  Hardware:
  - NodeMCU (or any other ESP8266 board)
  - RXB6 Receiver
  - AK-FST Transmitter (or similar)

  Pinout (configurable below):
  - Receiver data pin -> D2
  - Transmitter data pin -> D1
*/

// --- Includes ---
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <FS.h>
#include "RCSwitch.h"

// --- Pin Definitions ---
#define RX_PIN 2 // GPIO2 (D4) on NodeMCU. Change if needed.
#define TX_PIN 0 // GPIO0 (D3) on NodeMCU. Change if needed.

// --- Globals ---
RCSwitch mySwitch = RCSwitch();
ESP8266WebServer server(80);

const char *ssid = "BarrierCloner";
const char *password = "12345678";

// --- Function Prototypes ---
void handleRoot();
void handleGetKeys();
void handleRecord();
void handleSend();
void handleDelete();
void handleNotFound();
String getContentType(String filename);
bool handleFileRead(String path);

// --- Setup ---
void setup() {
  Serial.begin(115200);
  Serial.println("Starting Barrier Key Cloner...");

  // Initialize receiver and transmitter pins
  mySwitch.enableReceive(RX_PIN);
  mySwitch.enableTransmit(TX_PIN);

  // Initialize SPIFFS
  if (!SPIFFS.begin()) {
    Serial.println("Failed to mount file system. Formatting...");
    SPIFFS.format();
    Serial.println("File system formatted. Please restart.");
    return;
  }
  Serial.println("File system mounted.");

  // Create keys directory if it doesn't exist
  if (!SPIFFS.exists("/keys")) {
    SPIFFS.mkdir("/keys");
    Serial.println("Created /keys directory");
  }

  // Start WiFi Access Point
  WiFi.softAP(ssid, password);
  IPAddress myIP = WiFi.softAPIP();
  Serial.print("AP IP address: ");
  Serial.println(myIP);

  // --- Web Server Routes ---
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/keys", HTTP_GET, handleGetKeys);
  server.on("/api/record", HTTP_POST, handleRecord);
  server.on("/api/send", HTTP_POST, handleSend);
  server.on("/api/delete", HTTP_DELETE, handleDelete);

  // Serve static files from SPIFFS
  server.onNotFound([]() {
    if (!handleFileRead(server.uri())) {
      handleNotFound();
    }
  });

  server.begin();
  Serial.println("HTTP server started.");
}

// --- Main Loop ---
void loop() {
  server.handleClient();
  // The rc-switch receiving logic will be handled on-demand in the /api/record handler
}

// --- Web Server Handlers ---

void handleRoot() {
  handleFileRead("/index.html");
}

void handleGetKeys() {
  String json = "[";
  Dir dir = SPIFFS.openDir("/keys");
  bool first = true;
  while (dir.next()) {
    if (!first) {
      json += ",";
    }
    json += "\"" + dir.fileName() + "\"";
    first = false;
  }
  json += "]";
  server.send(200, "application/json", json);
}

void handleRecord() {
    mySwitch.enableReceive(RX_PIN);
    Serial.println("Recording started... Press a button on your remote.");

    unsigned long startTime = millis();
    while (millis() - startTime < 10000) { // 10-second timeout
        if (mySwitch.available()) {
            unsigned int *raw_data = mySwitch.getReceivedRawdata();
            unsigned int data_length = mySwitch.getReceivedBitlength();
            unsigned int delay = mySwitch.getReceivedDelay();
            unsigned int protocol = mySwitch.getReceivedProtocol();

            // Create a unique filename
            String filename = "/keys/key_" + String(millis()) + ".txt";
            File f = SPIFFS.open(filename, "w");
            if (!f) {
                server.send(500, "text/plain", "Failed to create key file.");
                return;
            }

            // Save raw data to file
            f.println(delay);
            f.println(protocol);
            for (unsigned int i = 0; i < data_length * 2 + 1; i++) {
                f.print(raw_data[i]);
                if (i < data_length * 2) {
                    f.print(",");
                }
            }
            f.close();

            Serial.println("Signal recorded and saved to " + filename);
            server.send(200, "text/plain", "Signal recorded successfully!");
            mySwitch.resetAvailable();
            return;
        }
        delay(10);
    }

    server.send(408, "text/plain", "No signal received within 10 seconds.");
    mySwitch.resetAvailable();
}


void handleSend() {
    if (!server.hasArg("filename")) {
        server.send(400, "text/plain", "Bad Request: Missing filename");
        return;
    }
    String filename = server.arg("filename");
    File f = SPIFFS.open(filename, "r");
    if (!f) {
        server.send(404, "text/plain", "File not found.");
        return;
    }

    // Read data from file
    unsigned int delay = f.readStringUntil('\n').toInt();
    unsigned int protocol = f.readStringUntil('\n').toInt(); // Protocol not directly used for raw send, but good to have
    String rawStr = f.readString();
    f.close();

    // Parse raw timing data
    // Count commas to determine array size
    int data_length = 0;
    for (unsigned int i = 0; i < rawStr.length(); i++) {
        if (rawStr.charAt(i) == ',') data_length++;
    }
    data_length++;

    unsigned int timings[data_length];
    int str_index = 0;
    for (unsigned int i = 0; i < data_length; i++) {
        int next_comma = rawStr.indexOf(',', str_index);
        if (next_comma == -1) next_comma = rawStr.length();
        timings[i] = rawStr.substring(str_index, next_comma).toInt();
        str_index = next_comma + 1;
    }

    // Send the signal
    mySwitch.enableTransmit(TX_PIN);
    mySwitch.setTransmitRepeat(10); // Repeat send for reliability
    mySwitch.sendRaw(timings, data_length, delay);
    mySwitch.disableTransmit();

    Serial.println("Sent signal from " + filename);
    server.send(200, "text/plain", "Signal sent.");
}


void handleDelete() {
    if (!server.hasArg("filename")) {
        server.send(400, "text/plain", "Bad Request: Missing filename");
        return;
    }
    String filename = server.arg("filename");
    if (SPIFFS.remove(filename)) {
        server.send(200, "text/plain", "File deleted.");
        Serial.println("Deleted file: " + filename);
    } else {
        server.send(500, "text/plain", "Delete failed.");
        Serial.println("Failed to delete file: " + filename);
    }
}

void handleNotFound() {
  server.send(404, "text/plain", "Not Found");
}

// --- Utility Functions ---

String getContentType(String filename) {
  if (filename.endsWith(".html")) return "text/html";
  else if (filename.endsWith(".css")) return "text/css";
  else if (filename.endsWith(".js")) return "application/javascript";
  else if (filename.endsWith(".ico")) return "image/x-icon";
  return "text/plain";
}

bool handleFileRead(String path) {
  if (path.endsWith("/")) path += "index.html";
  String contentType = getContentType(path);
  if (SPIFFS.exists(path)) {
    File file = SPIFFS.open(path, "r");
    server.streamFile(file, contentType);
    file.close();
    return true;
  }
  return false;
}
