#include <esp_now.h>
#include <WiFi.h>

#define RELAY_PUMP 25

// --- เพิ่มชื่อ WiFi ของคุณเข้าไปในบอร์ด 2 ด้วย ---
const char* ssid = "ford";         
const char* password = "3.141592";

typedef struct struct_message {
  bool turnOn; 
} struct_message;

struct_message myData;

void OnDataRecv(const esp_now_recv_info *info, const uint8_t *incomingData, int len) {
  memcpy(&myData, incomingData, sizeof(myData));
  
  if(myData.turnOn == true) {
    digitalWrite(RELAY_PUMP, LOW); 
    Serial.println("Command: PUMP ON");
  } else {
    digitalWrite(RELAY_PUMP, HIGH); 
    Serial.println("Command: PUMP OFF");
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(RELAY_PUMP, OUTPUT);
  digitalWrite(RELAY_PUMP, HIGH); 

  WiFi.mode(WIFI_STA);
  
  // --- เพิ่มคำสั่งให้บอร์ด 2 ต่อ WiFi เพื่อจูน Channel ให้ตรงกับบอร์ด 1 ---
  Serial.print("Syncing WiFi Channel...");
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nChannel Synced!");

  if (esp_now_init() != ESP_OK) {
    Serial.println("Error initializing ESP-NOW");
    return;
  }

  esp_now_register_recv_cb(OnDataRecv);
  Serial.println("Pump Node Ready. Waiting for commands...");
}

void loop() {
}