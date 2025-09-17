#include <DHT.h>
#include <SoftwareSerial.h>
#include <Wire.h>
#include <RTClib.h>

#define PIR_PIN 2
#define LDR_PIN A0
#define OUTSIDE_LED 3
#define INSIDE_LED 7
#define FAN_PIN 4
#define DHTPIN 6
#define DHTTYPE DHT11
#define BT_RX 10
#define BT_TX 11

DHT dht(DHTPIN, DHTTYPE);
SoftwareSerial BT(BT_RX, BT_TX);
RTC_DS3231 rtc;

// --- Scheduling Structure ---
#define MAX_SCHEDULES 10
struct Schedule {
  bool active = false;
  int deviceId;
  bool action;
  long executionUnixTime;
};
Schedule scheduleList[MAX_SCHEDULES];

// --- State Management Variables ---
bool isManualMode_OutsideLight = false;
bool isManualMode_InsideLight = false;
bool isManualMode_Fan = false;
String btCommand;

const unsigned long MANUAL_MODE_TIMEOUT = 300000UL; // 60 seconds for easier testing
unsigned long manualModeStartTime_OutsideLight = 0;
unsigned long manualModeStartTime_InsideLight = 0;
unsigned long manualModeStartTime_Fan = 0;

// --- Timing Variables ---
unsigned long previousControlMillis = 0;
const long controlInterval = 200;
unsigned long previousStatusMillis = 0;
const long statusInterval = 2000;

// --- Forward Declarations ---
void processCommand(String command);
void parseScheduleCommand(String command);
void sendConfigInChunks();

// =================================================================
//                      SETUP FUNCTION
// =================================================================
void setup() {
  pinMode(PIR_PIN, INPUT);
  pinMode(OUTSIDE_LED, OUTPUT);
  pinMode(INSIDE_LED, OUTPUT);
  pinMode(FAN_PIN, OUTPUT);

  Serial.begin(9600);
  BT.begin(9600);
  dht.begin();
  
  if (!rtc.begin()) {
    Serial.println("Couldn't find RTC");
    while (1);
  }
  
  btCommand.reserve(50);
  Serial.println("Smart Home System Ready...");
}

// =================================================================
//                        MAIN LOOP
// =================================================================
void loop() {
  handleCommunications();

  unsigned long currentMillis = millis();
  if (currentMillis - previousControlMillis >= controlInterval) {
    previousControlMillis = currentMillis;
    handleAutomaticControls(); // CORRECTED NAME
    checkSchedules(); 
    checkManualModeTimeouts(); // CORRECTED NAME
  }
}

// =================================================================
//               COMMUNICATION MANAGER FUNCTIONS
// =================================================================
void handleCommunications() {
  receiveAndProcessCommands();

  unsigned long currentMillis = millis();
  if (currentMillis - previousStatusMillis >= statusInterval) {
    previousStatusMillis = currentMillis;
    sendStatusUpdate();
  }
}

void receiveAndProcessCommands() {
  while (BT.available()) {
    char c = BT.read();
    if (c == '\n') {
      processCommand(btCommand);
      btCommand = "";
    } else {
      btCommand += c;
    }
  }
}

void sendStatusUpdate() {
  if (!BT.isListening()) { return; }
  float temp = dht.readTemperature();
  float hum = dht.readHumidity();
  int ldr = analogRead(LDR_PIN);
  int pir = digitalRead(PIR_PIN);
  int outLedState = digitalRead(OUTSIDE_LED);
  int inLedState = digitalRead(INSIDE_LED);
  int fanState = digitalRead(FAN_PIN);
  
  String status = "STATUS:" + String(temp, 1) + "," + String(hum, 0) + "," + String(ldr) + "," + String(pir) + "," + String(outLedState) + "," + String(inLedState) + "," + String(fanState);
  BT.println(status);
  Serial.println("Sent: " + status);
}

void processCommand(String command) {
  command.trim();
  Serial.print("Received Command: ");
  Serial.println(command);

  if (command == "GET_CONFIG") {
    sendConfigInChunks();
  } else if (command.startsWith("CMD:")) {
    int firstColon = command.indexOf(':');
    int secondColon = command.indexOf(':', firstColon + 1);
    int deviceId = command.substring(firstColon + 1, secondColon).toInt();
    String action = command.substring(secondColon + 1);
    int state = (action == "ON") ? HIGH : LOW;
    
    switch (deviceId) {
      case OUTSIDE_LED: isManualMode_OutsideLight = true; manualModeStartTime_OutsideLight = millis(); break;
      case INSIDE_LED:  isManualMode_InsideLight = true;  manualModeStartTime_InsideLight = millis(); break;
      case FAN_PIN:     isManualMode_Fan = true;          manualModeStartTime_Fan = millis(); break;
    }
    digitalWrite(deviceId, state);
    BT.println("ACK: " + String(deviceId) + " set to " + action);
  }
  else if (command.startsWith("SCH:")) {
    parseScheduleCommand(command);
  }
  else if (command == "MODE:AUTO") {
    isManualMode_OutsideLight = false;
    isManualMode_InsideLight = false;
    isManualMode_Fan = false;
    BT.println("ACK: All devices returned to AUTO mode.");
  }
}

void sendConfigInChunks() {
    delay(200);
    BT.print("CONFIG:3,Outside Light,light;");
    delay(20);
    BT.print("7,Inside Light,light;");
    delay(20);
    BT.print("4,Ceiling Fan,fan\n"); 
    Serial.println("Sent config in chunks.");
}

void parseScheduleCommand(String command) {
  int slot = -1;
  for (int i = 0; i < MAX_SCHEDULES; i++) {
    if (!scheduleList[i].active) {
      slot = i;
      break;
    }
  }
  if (slot == -1) { BT.println("ERR: Schedule list is full."); return; }

  command.remove(0, 4); // Remove "SCH:"
  char type;
  int deviceId, p1, p2;
  String actionStr;
  
  int firstColon = command.indexOf(':');
  deviceId = command.substring(0, firstColon).toInt();
  command.remove(0, firstColon + 1);
  firstColon = command.indexOf(':');
  actionStr = command.substring(0, firstColon);
  command.remove(0, firstColon + 1);
  type = command.charAt(0);
  command.remove(0, 2);
  
  bool action = (actionStr == "ON");
  DateTime now = rtc.now();
  long executionTime = 0;

  if (type == 'T') {
    p1 = command.toInt(); // minutes
    executionTime = now.unixtime() + (p1 * 60L);
    BT.println("ACK: Timer set.");
  } else if (type == 'A') {
    firstColon = command.indexOf(':');
    p1 = command.substring(0, firstColon).toInt(); // hour
    p2 = command.substring(firstColon + 1).toInt(); // minute
    DateTime future(now.year(), now.month(), now.day(), p1, p2, 0);
    if (future.unixtime() < now.unixtime()) {
      future = future + TimeSpan(1, 0, 0, 0); // Add one day
    }
    executionTime = future.unixtime();
    BT.println("ACK: Schedule set.");
  } else {
    BT.println("ERR: Unknown schedule type.");
    return;
  }
  
  scheduleList[slot].active = true;
  scheduleList[slot].deviceId = deviceId;
  scheduleList[slot].action = action;
  scheduleList[slot].executionUnixTime = executionTime;
  Serial.println("New schedule stored.");
}

// =================================================================
//               CONTROL AND LOGIC FUNCTIONS
// =================================================================
void handleAutomaticControls() {
  if (!isManualMode_OutsideLight) {
    int ldrValue = analogRead(LDR_PIN);
    digitalWrite(OUTSIDE_LED, (ldrValue < 400) ? LOW : HIGH);
  }
  DateTime now = rtc.now();
  if (!isManualMode_InsideLight) {
    int motionDetected = digitalRead(PIR_PIN);
    digitalWrite(INSIDE_LED, (motionDetected == HIGH && now.hour() < 22) ? HIGH : LOW);
  }
  if (!isManualMode_Fan) {
    float temperatureC = dht.readTemperature();
    if (!isnan(temperatureC)) {
      digitalWrite(FAN_PIN, (temperatureC > 31) ? HIGH : LOW);
    }
  }
}

void checkSchedules() {
  DateTime now = rtc.now();
  long currentUnixTime = now.unixtime();

  for (int i = 0; i < MAX_SCHEDULES; i++) {
    if (scheduleList[i].active && currentUnixTime >= scheduleList[i].executionUnixTime) {
      int id = scheduleList[i].deviceId;
      bool action = scheduleList[i].action;

      Serial.print("Executing schedule for device ID: ");
      Serial.println(id);

      digitalWrite(id, action);
      if (id == OUTSIDE_LED) { isManualMode_OutsideLight = true; manualModeStartTime_OutsideLight = millis(); }
      if (id == INSIDE_LED)  { isManualMode_InsideLight = true;  manualModeStartTime_InsideLight = millis(); }
      if (id == FAN_PIN)    { isManualMode_Fan = true;          manualModeStartTime_Fan = millis(); }
      
      scheduleList[i].active = false;
    }
  }
}

void checkManualModeTimeouts() {
  unsigned long currentTime = millis();

  if (isManualMode_OutsideLight && (currentTime - manualModeStartTime_OutsideLight > MANUAL_MODE_TIMEOUT)) {
    isManualMode_OutsideLight = false;
    Serial.println("Outside Light reverted to AUTO mode.");
  }
  if (isManualMode_InsideLight && (currentTime - manualModeStartTime_InsideLight > MANUAL_MODE_TIMEOUT)) {
    isManualMode_InsideLight = false;
    Serial.println("Inside Light reverted to AUTO mode.");
  }
  if (isManualMode_Fan && (currentTime - manualModeStartTime_Fan > MANUAL_MODE_TIMEOUT)) {
    isManualMode_Fan = false;
    Serial.println("Fan reverted to AUTO mode.");
  }
}