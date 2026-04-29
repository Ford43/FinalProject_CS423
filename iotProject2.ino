#include <WiFi.h>
#include <DHT.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>
#include <Wire.h> 
#include <esp_now.h>

// --- 1. ตั้งค่า Wi-Fi และ Google Sheets ---
const char* ssid = "ford";         
const char* password = "3.141592"; 
const char* webAppUrl = "https://script.google.com/macros/s/AKfycbz5fAHFcFnvcdf2WdCpXlb_dwkF6PpHLb5LwIzQR8EPxlqUMCasti5MpXkvuW5ze_Ef/exec";

// --- 2. กำหนดขา Pin ---
#define DHTPIN 4
#define DHTTYPE DHT11
#define SOIL_PIN 34
#define LDR_PIN 35
#define PIR_PIN 13
#define BUZZER_PIN 14  
#define LED_RED 26
#define LED_GREEN 27

// --- 3. ตั้งค่าอุปกรณ์ ---
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
DHT dht(DHTPIN, DHTTYPE);
WebServer server(80);

// --- 4. ตั้งค่า ESP-NOW ---
uint8_t pumpNodeAddress[] = {0xA4, 0xF0, 0x0F, 0x63, 0x9B, 0xA8};

typedef struct struct_message {
  bool turnOn;
} struct_message;

struct_message pumpCommand;
esp_now_peer_info_t peerInfo;

// --- 5. ตัวแปรควบคุมระบบ (Global) ---
bool intruderAlert = false;
int pumpMode = 0; 
float t = 0, h = 0;
int soilPercent = 0;
int lightVal = 0;
unsigned long lastSendTime = 0;
const long sendInterval = 10000; 
bool isPumpWorking = false; 

// ประกาศตัวแปรสำหรับ FreeRTOS Task
TaskHandle_t TaskAI; 

void handleRoot() {
  String html = "<html><head><meta charset='UTF-8' name='viewport' content='width=device-width, initial-scale=1'>";
  html += "<style>body{font-family:sans-serif; text-align:center; background:#f4f7f6;} ";
  html += ".card{background:white; padding:20px; border-radius:15px; margin:10px auto; max-width:400px; box-shadow:0 4px 6px rgba(0,0,0,0.1);} ";
  html += ".alert-box{background:#e74c3c; color:white; padding:20px; border-radius:15px; margin:10px auto; max-width:400px; font-weight:bold;} ";
  html += ".btn{width:100%; height:50px; margin:5px 0; border:none; border-radius:10px; color:white; font-weight:bold; font-size:16px;} ";
  html += ".on{background:#2ecc71;} .off{background:#e74c3c;} .auto{background:#3498db;}</style>";
  html += "<meta http-equiv='refresh' content='3'></head><body>";
  html += "<h1>🌿 Smart Garden AI</h1>";

  if (intruderAlert) {
    html += "<div class='alert-box'>⚠️ ตรวจพบผู้บุกรุก!<br><br>";
    html += "<a href='/resetAlert'><button class='btn off' style='background:#c0392b;'>RESET การแจ้งเตือน</button></a></div>";
  }

  html += "<div class='card'><h3>Mode: " + String(pumpMode == 0 ? "AUTO (AI Cloud)" : (pumpMode == 1 ? "MANUAL ON" : "MANUAL OFF")) + "</h3>";
  html += "<a href='/pumpAUTO'><button class='btn auto'>โหมดอัตโนมัติ (AI)</button></a>";
  html += "<a href='/pumpON'><button class='btn on'>เปิดปั๊ม (Manual)</button></a>";
  html += "<a href='/pumpOFF'><button class='btn off'>ปิดปั๊ม (Manual)</button></a></div>";
  html += "<div class='card'><h3>Data</h3><p>Temp: " + String(t,1) + " C | Hum: " + String(h,1) + " %</p><p>Soil: " + String(soilPercent) + "% | Light: " + String(lightVal) + "</p></div>";
  html += "</body></html>";
  server.send(200, "text/html", html);
}

void redirect() { server.sendHeader("Location", "/"); server.send(303); }

// =========================================================================
// ฟังก์ชัน Task สำหรับคุยกับ AI แบบแยก Core (รันอยู่บน Core 0 ตลอดเวลา)
// =========================================================================
void aiCommunicationTask(void * pvParameters) {
  for(;;) { // ลูปไม่มีที่สิ้นสุดสำหรับ Task
    if (millis() - lastSendTime > sendInterval) { 
      if (WiFi.status() == WL_CONNECTED) {
        WiFiClientSecure client;
        client.setInsecure(); 
        HTTPClient http;
        
        // ต่อ URL พร้อมค่าเซ็นเซอร์ทั้งหมดส่งไปให้ AI ประมวลผล
        String url = String(webAppUrl) + "?temp=" + String(t) + "&humid=" + String(h) + "&soil=" + String(soilPercent) + "&light=" + String(lightVal) + "&intruder=" + String(intruderAlert ? 1 : 0);
        
        Serial.println("[Core 0] Requesting AI Decision...");
        
        if (http.begin(client, url)) {
          http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
          int httpCode = http.GET(); // ตรงนี้จะบล็อกและหน่วง แต่ไม่กระทบจอ OLED เพราะอยู่คนละ Core!
          
          if (httpCode > 0) {
            String response = http.getString();
            response.trim(); 
            Serial.println("[Core 0] AI Reply: [" + response + "]");
            
            // ถ้าอยู่ในโหมด AUTO ให้ทำตามคำสั่ง AI ทันที
            if (pumpMode == 0) { 
              // เช็คซ้ำอีกรอบว่าตอนที่ AI สั่ง ON มา ดินมันชื้นไปเรียบร้อยหรือยัง
              if (response.indexOf("ON") >= 0 && soilPercent < 30) { 
                isPumpWorking = true;
                pumpCommand.turnOn = true;
                esp_now_send(pumpNodeAddress, (uint8_t *) &pumpCommand, sizeof(pumpCommand));
              } 
              else if (response.indexOf("OFF") >= 0) {
                isPumpWorking = false;
                pumpCommand.turnOn = false;
                esp_now_send(pumpNodeAddress, (uint8_t *) &pumpCommand, sizeof(pumpCommand));
              }
            }
          } else {
            Serial.println("[Core 0] HTTP Error");
          }
          http.end();
        }
      }
      lastSendTime = millis();
    }
    // หน่วงเวลาให้ CPU Core 0 ได้พักหายใจ 100ms
    vTaskDelay(100 / portTICK_PERIOD_MS); 
  }
}

// ฟังก์ชันเช็คว่าบอร์ด 2 ได้รับข้อมูลไหม (อัปเดตรองรับ ESP32 Core v3.x.x)
void OnDataSent(const esp_now_send_info_t *info, esp_now_send_status_t status) {
  Serial.print("[ESP-NOW] ส่งข้อมูลไปที่ปั๊ม: ");
  Serial.println(status == ESP_NOW_SEND_SUCCESS ? "✅ สำเร็จ (Delivery Success)" : "❌ ล้มเหลว (Delivery Fail)");
}

void setup() {
  Serial.begin(115200);
  pinMode(BUZZER_PIN, OUTPUT); pinMode(PIR_PIN, INPUT);
  pinMode(LED_RED, OUTPUT); pinMode(LED_GREEN, OUTPUT);
  pinMode(LDR_PIN, INPUT);

  // เริ่มต้นจอ OLED
  Wire.begin();
  Wire.setClock(100000); 
  if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) Serial.println("OLED failed");
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0,10);
  display.print("Connecting WiFi...");
  display.display();

  dht.begin();

  WiFi.disconnect();
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.println("\n[SUCCESS] IP: " + WiFi.localIP().toString());

  // ตั้งค่า Route Web Server
  server.on("/", handleRoot);
  server.on("/pumpAUTO", []() { pumpMode = 0; redirect(); });
  server.on("/pumpON", []() { 
    pumpMode = 1; isPumpWorking = true; pumpCommand.turnOn = true;
    esp_now_send(pumpNodeAddress, (uint8_t *) &pumpCommand, sizeof(pumpCommand));
    redirect(); 
  });
  server.on("/pumpOFF", []() { 
    pumpMode = 2; isPumpWorking = false; pumpCommand.turnOn = false;
    esp_now_send(pumpNodeAddress, (uint8_t *) &pumpCommand, sizeof(pumpCommand));
    redirect(); 
  });
  server.on("/resetAlert", []() { intruderAlert = false; analogWrite(BUZZER_PIN, 0); redirect(); });

  // ตั้งค่า ESP-NOW
  // --- เริ่มต้นตั้งค่า ESP-NOW (ฉบับอัปเกรด) ---
  if (esp_now_init() != ESP_OK) {
    Serial.println("Error initializing ESP-NOW");
  } else {
    // 1. ลงทะเบียนฟังก์ชันเช็คสถานะการส่งที่เราเพิ่งสร้าง
    esp_now_register_send_cb(OnDataSent);
    
    // 2. ตั้งค่าบอร์ดปลายทาง
    memcpy(peerInfo.peer_addr, pumpNodeAddress, 6);
    peerInfo.channel = WiFi.channel();  
    peerInfo.encrypt = false;
    
    // *** จุดสำคัญมาก: บังคับให้ส่งผ่านช่องทาง WiFi (แก้บั๊ก ESP32 เวอร์ชั่นใหม่) ***
    peerInfo.ifidx = WIFI_IF_STA; 
    
    if (esp_now_add_peer(&peerInfo) != ESP_OK) {
      Serial.println("Failed to add peer");
    }
  }
  
  server.begin();

  // *** สร้าง Task ให้ฟังก์ชัน aiCommunicationTask ไปรันบน Core 0 ***
  xTaskCreatePinnedToCore(
    aiCommunicationTask, // ฟังก์ชันที่จะรัน
    "TaskAI",            // ชื่อ Task
    10000,               // ขนาด Stack Size
    NULL,                // พารามิเตอร์ส่งเข้า Task
    1,                   // ความสำคัญ (Priority)
    &TaskAI,             // Task Handle
    0                    // ระบุให้รันบน Core 0
  );
}

// =========================================================================
// Loop หลักของระบบ (รันอยู่บน Core 1 คอยอัปเดตจอและเซ็นเซอร์อย่างรวดเร็ว)
// =========================================================================
void loop() {
  server.handleClient(); // จัดการ Web Server

  // อ่านค่าเซ็นเซอร์ทั้งหมด
  int pirState = digitalRead(PIR_PIN);
  h = dht.readHumidity();
  t = dht.readTemperature();
  soilPercent = constrain(map(analogRead(SOIL_PIN), 4095, 1500, 0, 100), 0, 100);
  // --- เปลี่ยน LDR เป็นแบบ Digital (DO) ---
  int doStatus = digitalRead(LDR_PIN);
  if (doStatus == LOW) {
    lightVal = 100; // สว่าง
  } else {
    lightVal = 0;   // มืด
  }
  // จัดการระบบผู้บุกรุก
  if (pirState == HIGH) intruderAlert = true; 
  if (digitalRead(PIR_PIN) == HIGH) {
    delay(50); 
    if (digitalRead(PIR_PIN) == HIGH) intruderAlert = true; 
  }
  if (intruderAlert) {
    analogWrite(BUZZER_PIN, 10); // ปรับตัวเลขจาก 10-50 ได้ตามความดังที่ต้องการ (สูงสุดคือ 255)
  } else {
    analogWrite(BUZZER_PIN, 0); 
  } 

  // แสดงผลไฟสถานะ
  digitalWrite(LED_GREEN, isPumpWorking); 
  digitalWrite(LED_RED, !isPumpWorking);  

  // =========================================================
  // ระบบตัดน้ำทันที (Local Cut-off) สั่งปิดหน้างานโดยไม่ต้องรอ AI
  // =========================================================
  if (pumpMode == 0 && isPumpWorking == true) {
    // สมมติว่าถ้าความชื้นดินแตะ 30% คือชื้นพอแล้ว (ปรับตัวเลขได้ตามต้องการ)
    if (soilPercent >= 30) { 
      isPumpWorking = false;
      pumpCommand.turnOn = false;
      esp_now_send(pumpNodeAddress, (uint8_t *) &pumpCommand, sizeof(pumpCommand));
      Serial.println("[Core 1] Local Override: ดินชื้นแล้ว สั่งตัดการทำงานปั๊มทันที!");
    }
  }
  // รีเฟรชหน้าจอ OLED ทันทีโดยไม่ต้องรอ AI
  display.clearDisplay();
  display.setCursor(0,0);
  display.printf("Temp: %.1f C\nHum : %.1f %%\nSoil: %d %%\nLight: %d\n", t, h, soilPercent, lightVal);
  display.print("Pump: "); display.println(isPumpWorking ? "WORKING" : "OFF");
  display.print("Sec : "); display.println(intruderAlert ? "!! ALERT !!" : "Normal");
  display.display();

  // *** โค้ดส่งข้อมูลไป Google หายไปจากตรงนี้แล้ว เพราะย้ายไปรันใน Core 0 แทน ***
  
  delay(100); // หน่วง loop เล็กน้อยเพื่อความเสถียร
}