/*
 * Sistem Monitoring Suhu, Kelembapan & Gas
 * ESP32 + DHT11 + MQ135 + LCD + SD Card + Web Server
 */

#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <DHT.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <SPI.h>
#include <SD.h>
#include <ArduinoJson.h>
#include <time.h>

// ==================== KONFIGURASI WiFi ====================
const char* ssid = "tempat ada";         // Ganti dengan nama WiFi
const char* password = "polban46";  // Ganti dengan password WiFi

// ==================== KONFIGURASI PIN ====================
#define DHT_PIN 4
#define DHT_TYPE DHT11
#define MQ135_PIN 32
#define SD_CS 5

// ==================== KONFIGURASI LCD ====================
// Alamat I2C LCD biasanya 0x27 atau 0x3F
LiquidCrystal_I2C lcd(0x27, 20, 4);

// ==================== INISIALISASI OBJEK ====================
DHT dht(DHT_PIN, DHT_TYPE);
AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

// ==================== VARIABEL GLOBAL ====================
float temperature = 0;
float humidity = 0;
int gasValue = 0;
int gasPPM = 0;

bool isMonitoring = false;
unsigned long lastReadTime = 0;
unsigned long readInterval = 2000; // Default 2 detik

// Batas alarm (bisa diubah dari web)
float tempHighLimit = 35.0;
float tempLowLimit = 10.0;
float humidityHighLimit = 80.0;
float humidityLowLimit = 20.0;
int gasHighLimit = 1000;

// Buffer data untuk grafik (simpan 100 data terakhir)
#define MAX_DATA_POINTS 100
float tempHistory[MAX_DATA_POINTS];
float humHistory[MAX_DATA_POINTS];
int gasHistory[MAX_DATA_POINTS];
unsigned long timeHistory[MAX_DATA_POINTS];
int dataIndex = 0;
int dataCount = 0;

// Status alarm
bool alarmActive = false;
String alarmMessage = "";

// ==================== FUNGSI KONVERSI GAS ====================
int convertToPPM(int analogValue) {
    // Konversi sederhana - untuk akurasi lebih baik perlu kalibrasi
    // MQ135: semakin tinggi nilai = semakin banyak gas
    float voltage = analogValue * (3.3 / 4095.0);
    float ratio = voltage / 3.3;
    int ppm = (int)(ratio * 5000); // Estimasi kasar
    return ppm;
}

// ==================== FUNGSI BACA SENSOR ====================
void readSensors() {
    // Baca DHT11
    float newTemp = dht.readTemperature();
    float newHum = dht.readHumidity();
    
    // Baca MQ135
    gasValue = analogRead(MQ135_PIN);
    gasPPM = convertToPPM(gasValue);
    
    // Validasi pembacaan DHT
    if (!isnan(newTemp) && !isnan(newHum)) {
        temperature = newTemp;
        humidity = newHum;
    }
    
    // Simpan ke history
    tempHistory[dataIndex] = temperature;
    humHistory[dataIndex] = humidity;
    gasHistory[dataIndex] = gasPPM;
    timeHistory[dataIndex] = millis();
    
    dataIndex = (dataIndex + 1) % MAX_DATA_POINTS;
    if (dataCount < MAX_DATA_POINTS) dataCount++;
    
    // Cek alarm
    checkAlarm();
}

// ==================== FUNGSI CEK ALARM ====================
void checkAlarm() {
    alarmActive = false;
    alarmMessage = "";
    
    if (temperature > tempHighLimit) {
        alarmActive = true;
        alarmMessage += "⚠️ Suhu TINGGI! ";
    }
    if (temperature < tempLowLimit) {
        alarmActive = true;
        alarmMessage += "⚠️ Suhu RENDAH! ";
    }
    if (humidity > humidityHighLimit) {
        alarmActive = true;
        alarmMessage += "⚠️ Kelembapan TINGGI! ";
    }
    if (humidity < humidityLowLimit) {
        alarmActive = true;
        alarmMessage += "⚠️ Kelembapan RENDAH! ";
    }
    if (gasPPM > gasHighLimit) {
        alarmActive = true;
        alarmMessage += "⚠️ Gas BERBAHAYA! ";
    }
}

// ==================== FUNGSI UPDATE LCD ====================
void updateLCD() {
    lcd.clear();
    
    // Baris 1: Judul
    lcd.setCursor(0, 0);
    lcd.print("==MONITORING SYSTEM==");
    
    // Baris 2: Suhu
    lcd.setCursor(0, 1);
    lcd.print("Suhu: ");
    lcd.print(temperature, 1);
    lcd.print((char)223); // Simbol derajat
    lcd.print("C");
    
    // Baris 3: Kelembapan
    lcd.setCursor(0, 2);
    lcd.print("Kelembapan: ");
    lcd.print(humidity, 1);
    lcd.print("%");
    
    // Baris 4: Gas atau Alarm
    lcd.setCursor(0, 3);
    if (alarmActive) {
        lcd.print("!! ALARM AKTIF !!");
    } else {
        lcd.print("Gas: ");
        lcd.print(gasPPM);
        lcd.print(" PPM");
    }
}

// ==================== FUNGSI SIMPAN KE SD ====================
void saveToSD() {
    if (!SD.begin(SD_CS)) {
        Serial.println("SD Card gagal!");
        return;
    }
    
    File file = SD.open("/datalog.csv", FILE_APPEND);
    if (file) {
        // Format: timestamp,suhu,kelembapan,gas
        String dataLine = String(millis()) + "," +
                         String(temperature, 2) + "," +
                         String(humidity, 2) + "," +
                         String(gasPPM);
        file.println(dataLine);
        file.close();
        Serial.println("Data tersimpan ke SD Card");
    } else {
        Serial.println("Gagal membuka file!");
    }
}

// ==================== FUNGSI EXPORT SEMUA DATA ====================
String exportAllData() {
    String csv = "Waktu(ms),Suhu(C),Kelembapan(%),Gas(PPM)\n";
    
    int startIdx = (dataCount < MAX_DATA_POINTS) ? 0 : dataIndex;
    for (int i = 0; i < dataCount; i++) {
        int idx = (startIdx + i) % MAX_DATA_POINTS;
        csv += String(timeHistory[idx]) + "," +
               String(tempHistory[idx], 2) + "," +
               String(humHistory[idx], 2) + "," +
               String(gasHistory[idx]) + "\n";
    }
    return csv;
}

// ==================== WEBSOCKET HANDLER ====================
void onWsEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, 
               AwsEventType type, void *arg, uint8_t *data, size_t len) {
    if (type == WS_EVT_CONNECT) {
        Serial.println("WebSocket client connected");
    } else if (type == WS_EVT_DISCONNECT) {
        Serial.println("WebSocket client disconnected");
    } else if (type == WS_EVT_DATA) {
        // Parse perintah dari web
        String message = String((char*)data).substring(0, len);
        StaticJsonDocument<200> doc;
        DeserializationError error = deserializeJson(doc, message);
        
        if (!error) {
            String cmd = doc["cmd"].as<String>();
            
            if (cmd == "start") {
                isMonitoring = true;
                Serial.println("Monitoring STARTED");
            }
            else if (cmd == "stop") {
                isMonitoring = false;
                Serial.println("Monitoring STOPPED");
            }
            else if (cmd == "setInterval") {
                readInterval = doc["value"].as<unsigned long>() * 1000;
                Serial.println("Interval set to: " + String(readInterval) + "ms");
            }
            else if (cmd == "setLimits") {
                tempHighLimit = doc["tempHigh"].as<float>();
                tempLowLimit = doc["tempLow"].as<float>();
                humidityHighLimit = doc["humHigh"].as<float>();
                humidityLowLimit = doc["humLow"].as<float>();
                gasHighLimit = doc["gasHigh"].as<int>();
                Serial.println("Limits updated");
            }
            else if (cmd == "saveSD") {
                saveToSD();
            }
        }
    }
}

// ==================== FUNGSI KIRIM DATA KE WEB ====================
void sendDataToWeb() {
    if (ws.count() > 0) {
        StaticJsonDocument<512> doc;
        doc["temp"] = temperature;
        doc["hum"] = humidity;
        doc["gas"] = gasPPM;
        doc["gasRaw"] = gasValue;
        doc["alarm"] = alarmActive;
        doc["alarmMsg"] = alarmMessage;
        doc["monitoring"] = isMonitoring;
        doc["interval"] = readInterval / 1000;
        
        // Kirim history untuk grafik
        JsonArray tempArr = doc.createNestedArray("tempHistory");
        JsonArray humArr = doc.createNestedArray("humHistory");
        JsonArray gasArr = doc.createNestedArray("gasHistory");
        
        int startIdx = (dataCount < MAX_DATA_POINTS) ? 0 : dataIndex;
        int pointsToSend = min(dataCount, 50); // Kirim 50 data terakhir
        int sendStartIdx = (dataIndex - pointsToSend + MAX_DATA_POINTS) % MAX_DATA_POINTS;
        
        for (int i = 0; i < pointsToSend; i++) {
            int idx = (sendStartIdx + i) % MAX_DATA_POINTS;
            tempArr.add(tempHistory[idx]);
            humArr.add(humHistory[idx]);
            gasArr.add(gasHistory[idx]);
        }
        
        String jsonString;
        serializeJson(doc, jsonString);
        ws.textAll(jsonString);
    }
}

// ==================== HALAMAN WEB (HTML/CSS/JS) ====================
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="id">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>Monitoring Suhu, Kelembapan & Gas</title>
    <script src="[cdn.jsdelivr.net](https://cdn.jsdelivr.net/npm/chart.js)"></script>
    <style>
        * {
            margin: 0;
            padding: 0;
            box-sizing: border-box;
        }
        
        body {
            font-family: 'Segoe UI', Tahoma, Geneva, Verdana, sans-serif;
            background: linear-gradient(135deg, #1a1a2e 0%, #16213e 100%);
            min-height: 100vh;
            color: #fff;
            padding: 20px;
        }
        
        .container {
            max-width: 1400px;
            margin: 0 auto;
        }
        
        h1 {
            text-align: center;
            margin-bottom: 30px;
            font-size: 2.5em;
            text-shadow: 2px 2px 4px rgba(0,0,0,0.3);
        }
        
        .status-bar {
            background: rgba(255,255,255,0.1);
            padding: 15px;
            border-radius: 10px;
            margin-bottom: 20px;
            display: flex;
            justify-content: space-between;
            align-items: center;
            flex-wrap: wrap;
            gap: 10px;
        }
        
        .status-indicator {
            display: flex;
            align-items: center;
            gap: 10px;
        }
        
        .status-dot {
            width: 15px;
            height: 15px;
            border-radius: 50%;
            background: #ff4444;
            animation: pulse 1s infinite;
        }
        
        .status-dot.active {
            background: #44ff44;
        }
        
        @keyframes pulse {
            0%, 100% { opacity: 1; }
            50% { opacity: 0.5; }
        }
        
        .alarm-banner {
            background: linear-gradient(90deg, #ff4444, #ff6666);
            padding: 15px;
            border-radius: 10px;
            margin-bottom: 20px;
            display: none;
            animation: shake 0.5s infinite;
            text-align: center;
            font-weight: bold;
            font-size: 1.2em;
        }
        
        .alarm-banner.show {
            display: block;
        }
        
        @keyframes shake {
            0%, 100% { transform: translateX(0); }
            25% { transform: translateX(-5px); }
            75% { transform: translateX(5px); }
        }
        
        .cards {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(250px, 1fr));
            gap: 20px;
            margin-bottom: 30px;
        }
        
        .card {
            background: rgba(255,255,255,0.1);
            backdrop-filter: blur(10px);
            border-radius: 20px;
            padding: 25px;
            text-align: center;
            transition: transform 0.3s, box-shadow 0.3s;
        }
        
        .card:hover {
            transform: translateY(-5px);
            box-shadow: 0 10px 30px rgba(0,0,0,0.3);
        }
        
        .card-icon {
            font-size: 3em;
            margin-bottom: 10px;
        }
        
        .card-value {
            font-size: 2.5em;
            font-weight: bold;
            margin: 10px 0;
        }
        
        .card-label {
            color: #aaa;
            font-size: 1.1em;
        }
        
        .card.temp { border-left: 5px solid #ff6b6b; }
        .card.hum { border-left: 5px solid #4ecdc4; }
        .card.gas { border-left: 5px solid #ffe66d; }
        
        .controls {
            background: rgba(255,255,255,0.1);
            padding: 25px;
            border-radius: 15px;
            margin-bottom: 30px;
        }
        
        .controls h3 {
            margin-bottom: 20px;
            color: #4ecdc4;
        }
        
        .control-group {
            display: flex;
            flex-wrap: wrap;
            gap: 15px;
            align-items: center;
            margin-bottom: 15px;
        }
        
        .btn {
            padding: 12px 30px;
            border: none;
            border-radius: 25px;
            cursor: pointer;
            font-size: 1em;
            font-weight: bold;
            transition: all 0.3s;
        }
        
        .btn-start {
            background: linear-gradient(135deg, #44ff44, #00cc00);
            color: #000;
        }
        
        .btn-stop {
            background: linear-gradient(135deg, #ff4444, #cc0000);
            color: #fff;
        }
        
        .btn-export {
            background: linear-gradient(135deg, #4ecdc4, #44a3aa);
            color: #000;
        }
        
        .btn:hover {
            transform: scale(1.05);
            box-shadow: 0 5px 20px rgba(0,0,0,0.3);
        }
        
        .btn:disabled {
            opacity: 0.5;
            cursor: not-allowed;
            transform: none;
        }
        
        input[type="number"] {
            padding: 10px 15px;
            border: 2px solid #4ecdc4;
            border-radius: 10px;
            background: rgba(255,255,255,0.1);
            color: #fff;
            font-size: 1em;
            width: 100px;
        }
        
        label {
            color: #aaa;
        }
        
        .chart-container {
            background: rgba(255,255,255,0.1);
            padding: 25px;
            border-radius: 15px;
            margin-bottom: 30px;
        }
        
        .chart-container h3 {
            margin-bottom: 20px;
            color: #4ecdc4;
        }
        
        canvas {
            max-height: 300px;
        }
        
        .table-container {
            background: rgba(255,255,255,0.1);
            padding: 25px;
            border-radius: 15px;
            overflow-x: auto;
        }
        
        .table-container h3 {
            margin-bottom: 20px;
            color: #4ecdc4;
        }
        
        table {
            width: 100%;
            border-collapse: collapse;
        }
        
        th, td {
            padding: 12px 15px;
            text-align: center;
            border-bottom: 1px solid rgba(255,255,255,0.1);
        }
        
        th {
            background: rgba(78, 205, 196, 0.3);
            color: #4ecdc4;
        }
        
        tr:hover {
            background: rgba(255,255,255,0.05);
        }
        
        .settings-grid {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(200px, 1fr));
            gap: 15px;
            margin-top: 20px;
        }
        
        .setting-item {
            display: flex;
            flex-direction: column;
            gap: 5px;
        }
        
        .setting-item label {
            font-size: 0.9em;
        }
        
        @media (max-width: 768px) {
            h1 { font-size: 1.8em; }
            .card-value { font-size: 2em; }
            .btn { padding: 10px 20px; }
        }
    </style>
</head>
<body>
    <div class="container">
        <h1>🌡️ Monitoring Suhu, Kelembapan & Gas</h1>
        
        <!-- Status Bar -->
        <div class="status-bar">
            <div class="status-indicator">
                <div class="status-dot" id="statusDot"></div>
                <span id="statusText">Tidak Aktif</span>
            </div>
            <div>
                <span>Interval: </span>
                <span id="currentInterval">2</span> detik
            </div>
            <div>
                <span>Terakhir Update: </span>
                <span id="lastUpdate">-</span>
            </div>
        </div>
        
        <!-- Alarm Banner -->
        <div class="alarm-banner" id="alarmBanner">
            <span id="alarmText">⚠️ PERINGATAN!</span>
        </div>
        
        <!-- Cards -->
        <div class="cards">
            <div class="card temp">
                <div class="card-icon">🌡️</div>
                <div class="card-value" id="tempValue">--</div>
                <div class="card-label">Suhu (°C)</div>
            </div>
            <div class="card hum">
                <div class="card-icon">💧</div>
                <div class="card-value" id="humValue">--</div>
                <div class="card-label">Kelembapan (%)</div>
            </div>
            <div class="card gas">
                <div class="card-icon">💨</div>
                <div class="card-value" id="gasValue">--</div>
                <div class="card-label">Gas (PPM)</div>
            </div>
        </div>
        
        <!-- Controls -->
        <div class="controls">
            <h3>⚙️ Kontrol Sistem</h3>
            <div class="control-group">
                <button class="btn btn-start" id="btnStart" onclick="startMonitoring()">
                    ▶️ START
                </button>
                <button class="btn btn-stop" id="btnStop" onclick="stopMonitoring()" disabled>
                    ⏹️ STOP
                </button>
                <button class="btn btn-export" onclick="exportToSD()">
                    💾 Simpan ke SD
                </button>
                <button class="btn btn-export" onclick="downloadCSV()">
                    📥 Download CSV
                </button>
            </div>
            
            <div class="control-group">
                <label>Interval Pembacaan:</label>
                <input type="number" id="intervalInput" value="2" min="1" max="60">
                <span>detik</span>
                <button class="btn" style="background:#4ecdc4;color:#000" onclick="setInterval()">
                    Set Interval
                </button>
            </div>
            
            <h3 style="margin-top:20px">⚠️ Pengaturan Batas Alarm</h3>
            <div class="settings-grid">
                <div class="setting-item">
                    <label>Suhu Maks (°C)</label>
                    <input type="number" id="tempHighInput" value="35">
                </div>
                <div class="setting-item">
                    <label>Suhu Min (°C)</label>
                    <input type="number" id="tempLowInput" value="10">
                </div>
                <div class="setting-item">
                    <label>Kelembapan Maks (%)</label>
                    <input type="number" id="humHighInput" value="80">
                </div>
                <div class="setting-item">
                    <label>Kelembapan Min (%)</label>
                    <input type="number" id="humLowInput" value="20">
                </div>
                <div class="setting-item">
                    <label>Gas Maks (PPM)</label>
                    <input type="number" id="gasHighInput" value="1000">
                </div>
            </div>
            <button class="btn" style="background:#ff6b6b;color:#000;margin-top:15px" onclick="setLimits()">
                ⚠️ Set Batas Alarm
            </button>
        </div>
        
        <!-- Chart -->
        <div class="chart-container">
            <h3>📈 Grafik Real-time</h3>
            <canvas id="sensorChart"></canvas>
        </div>
        
        <!-- Table -->
        <div class="table-container">
            <h3>📋 Data Terbaru</h3>
            <table>
                <thead>
                    <tr>
                        <th>No</th>
                        <th>Waktu</th>
                        <th>Suhu (°C)</th>
                        <th>Kelembapan (%)</th>
                        <th>Gas (PPM)</th>
                        <th>Status</th>
                    </tr>
                </thead>
                <tbody id="dataTable">
                    <tr>
                        <td colspan="6">Menunggu data...</td>
                    </tr>
                </tbody>
            </table>
        </div>
    </div>
    
    <script>
        // WebSocket connection
        let ws;
        let chart;
        let tableData = [];
        
        function connectWebSocket() {
            ws = new WebSocket(`ws://${window.location.hostname}/ws`);
            
            ws.onopen = function() {
                console.log('WebSocket Connected');
            };
            
            ws.onmessage = function(event) {
                const data = JSON.parse(event.data);
                updateUI(data);
            };
            
            ws.onclose = function() {
                console.log('WebSocket Disconnected. Reconnecting...');
                setTimeout(connectWebSocket, 2000);
            };
            
            ws.onerror = function(error) {
                console.log('WebSocket Error:', error);
            };
        }
        
        function updateUI(data) {
            // Update values
            document.getElementById('tempValue').textContent = data.temp.toFixed(1);
            document.getElementById('humValue').textContent = data.hum.toFixed(1);
            document.getElementById('gasValue').textContent = data.gas;
            
            // Update status
            const statusDot = document.getElementById('statusDot');
            const statusText = document.getElementById('statusText');
            if (data.monitoring) {
                statusDot.classList.add('active');
                statusText.textContent = 'Aktif';
                document.getElementById('btnStart').disabled = true;
                document.getElementById('btnStop').disabled = false;
            } else {
                statusDot.classList.remove('active');
                statusText.textContent = 'Tidak Aktif';
                document.getElementById('btnStart').disabled = false;
                document.getElementById('btnStop').disabled = true;
            }
            
            // Update interval display
            document.getElementById('currentInterval').textContent = data.interval;
            
            // Update last update time
            document.getElementById('lastUpdate').textContent = new Date().toLocaleTimeString();
            
            // Update alarm
            const alarmBanner = document.getElementById('alarmBanner');
            if (data.alarm) {
                alarmBanner.classList.add('show');
                document.getElementById('alarmText').textContent = data.alarmMsg;
            } else {
                alarmBanner.classList.remove('show');
            }
            
            // Update chart
            if (data.tempHistory && data.tempHistory.length > 0) {
                updateChart(data.tempHistory, data.humHistory, data.gasHistory);
            }
            
            // Update table
            addTableRow(data.temp, data.hum, data.gas, data.alarm);
        }
        
        function initChart() {
            const ctx = document.getElementById('sensorChart').getContext('2d');
            chart = new Chart(ctx, {
                type: 'line',
                data: {
                    labels: [],
                    datasets: [
                        {
                            label: 'Suhu (°C)',
                            data: [],
                            borderColor: '#ff6b6b',
                            backgroundColor: 'rgba(255,107,107,0.1)',
                            fill: true,
                            tension: 0.4
                        },
                        {
                            label: 'Kelembapan (%)',
                            data: [],
                            borderColor: '#4ecdc4',
                            backgroundColor: 'rgba(78,205,196,0.1)',
                            fill: true,
                            tension: 0.4
                        },
                        {
                            label: 'Gas (PPM/10)',
                            data: [],
                            borderColor: '#ffe66d',
                            backgroundColor: 'rgba(255,230,109,0.1)',
                            fill: true,
                            tension: 0.4
                        }
                    ]
                },
                options: {
                    responsive: true,
                    maintainAspectRatio: false,
                    plugins: {
                        legend: {
                            labels: { color: '#fff' }
                        }
                    },
                    scales: {
                        x: {
                            ticks: { color: '#aaa' },
                            grid: { color: 'rgba(255,255,255,0.1)' }
                        },
                        y: {
                            ticks: { color: '#aaa' },
                            grid: { color: 'rgba(255,255,255,0.1)' }
                        }
                    }
                }
            });
        }
        
        function updateChart(tempData, humData, gasData) {
            const labels = Array.from({length: tempData.length}, (_, i) => i + 1);
            
            chart.data.labels = labels;
            chart.data.datasets[0].data = tempData;
            chart.data.datasets[1].data = humData;
            chart.data.datasets[2].data = gasData.map(g => g / 10); // Scale gas for visibility
            chart.update('none');
        }
        
        let rowCounter = 0;
        function addTableRow(temp, hum, gas, alarm) {
            rowCounter++;
            const tbody = document.getElementById('dataTable');
            
            // Keep only last 20 rows
            if (tbody.rows.length > 20) {
                tbody.deleteRow(-1);
            }
            
            const row = tbody.insertRow(0);
            row.innerHTML = `
                <td>${rowCounter}</td>
                <td>${new Date().toLocaleTimeString()}</td>
                <td>${temp.toFixed(1)}</td>
                <td>${hum.toFixed(1)}</td>
                <td>${gas}</td>
                <td style="color:${alarm ? '#ff4444' : '#44ff44'}">${alarm ? '⚠️ ALARM' : '✅ Normal'}</td>
            `;
        }
        
        // Control functions
        function startMonitoring() {
            ws.send(JSON.stringify({cmd: 'start'}));
        }
        
        function stopMonitoring() {
            ws.send(JSON.stringify({cmd: 'stop'}));
        }
        
        function setInterval() {
            const interval = document.getElementById('intervalInput').value;
            ws.send(JSON.stringify({cmd: 'setInterval', value: parseInt(interval)}));
        }
        
        function setLimits() {
            ws.send(JSON.stringify({
                cmd: 'setLimits',
                tempHigh: parseFloat(document.getElementById('tempHighInput').value),
                tempLow: parseFloat(document.getElementById('tempLowInput').value),
                humHigh: parseFloat(document.getElementById('humHighInput').value),
                humLow: parseFloat(document.getElementById('humLowInput').value),
                gasHigh: parseInt(document.getElementById('gasHighInput').value)
            }));
            alert('Batas alarm berhasil diset!');
        }
        
        function exportToSD() {
            ws.send(JSON.stringify({cmd: 'saveSD'}));
            alert('Data disimpan ke SD Card!');
        }
        
        function downloadCSV() {
            // Create CSV from table data
            let csv = 'No,Waktu,Suhu(C),Kelembapan(%),Gas(PPM),Status\n';
            const rows = document.getElementById('dataTable').rows;
            for (let i = 0; i < rows.length; i++) {
                const cells = rows[i].cells;
                if (cells.length >= 6) {
                    csv += `${cells[0].textContent},${cells[1].textContent},${cells[2].textContent},${cells[3].textContent},${cells[4].textContent},${cells[5].textContent.replace('⚠️ ', '').replace('✅ ', '')}\n`;
                }
            }
            
            const blob = new Blob([csv], {type: 'text/csv'});
            const url = window.URL.createObjectURL(blob);
            const a = document.createElement('a');
            a.href = url;
            a.download = 'sensor_data_' + new Date().toISOString().slice(0,10) + '.csv';
            a.click();
        }
        
        // Initialize
        window.onload = function() {
            initChart();
            connectWebSocket();
        };
    </script>
</body>
</html>
)rawliteral";

// ==================== SETUP ====================
void setup() {
    Serial.begin(115200);
    Serial.println("\n=== Sistem Monitoring Dimulai ===");
    
    // Inisialisasi LCD
    Wire.begin(21, 22);
    lcd.init();
    lcd.backlight();
    lcd.setCursor(0, 0);
    lcd.print("  Initializing...");
    
    // Inisialisasi DHT
    dht.begin();
    Serial.println("DHT11 OK");
    
    // Inisialisasi SD Card
    if (SD.begin(SD_CS)) {
        Serial.println("SD Card OK");
        // Buat header file jika belum ada
        if (!SD.exists("/datalog.csv")) {
            File file = SD.open("/datalog.csv", FILE_WRITE);
            if (file) {
                file.println("Waktu(ms),Suhu(C),Kelembapan(%),Gas(PPM)");
                file.close();
            }
        }
    } else {
        Serial.println("SD Card GAGAL - lanjut tanpa SD");
    }
    
    // Koneksi WiFi
    lcd.setCursor(0, 1);
    lcd.print("Connecting WiFi...");
    WiFi.begin(ssid, password);
    
    int wifiAttempt = 0;
    while (WiFi.status() != WL_CONNECTED && wifiAttempt < 30) {
        delay(500);
        Serial.print(".");
        wifiAttempt++;
    }
    
    if (WiFi.status() == WL_CONNECTED) {
        Serial.println("\nWiFi Connected!");
        Serial.print("IP Address: ");
        Serial.println(WiFi.localIP());
        
        lcd.setCursor(0, 2);
        lcd.print("IP:");
        lcd.print(WiFi.localIP());
    } else {
        Serial.println("\nWiFi GAGAL!");
        lcd.setCursor(0, 2);
        lcd.print("WiFi GAGAL!");
    }
    
    // Setup WebSocket
    ws.onEvent(onWsEvent);
    server.addHandler(&ws);
    
    // Setup routes
    server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
        request->send_P(200, "text/html", index_html);
    });
    
    server.on("/export", HTTP_GET, [](AsyncWebServerRequest *request){
        String csv = exportAllData();
        request->send(200, "text/csv", csv);
    });
    
    // Start server
    server.begin();
    Serial.println("Web Server Started!");
    
    lcd.setCursor(0, 3);
    lcd.print("System Ready!");
    delay(2000);
}

// ==================== LOOP ====================
void loop() {
    // Bersihkan WebSocket clients yang disconnect
    ws.cleanupClients();
    
    // Baca sensor sesuai interval jika monitoring aktif
    if (isMonitoring && (millis() - lastReadTime >= readInterval)) {
        lastReadTime = millis();
        readSensors();
        updateLCD();
        sendDataToWeb();
        
        Serial.printf("Temp: %.1f°C | Hum: %.1f%% | Gas: %d PPM\n", 
                      temperature, humidity, gasPPM);
    }
    
    // Update LCD meskipun tidak monitoring (untuk info status)
    static unsigned long lastLCDUpdate = 0;
    if (!isMonitoring && (millis() - lastLCDUpdate >= 5000)) {
        lastLCDUpdate = millis();
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("==MONITORING SYSTEM==");
        lcd.setCursor(0, 1);
        lcd.print("Status: STANDBY");
        lcd.setCursor(0, 2);
        lcd.print("IP:");
        lcd.print(WiFi.localIP());
        lcd.setCursor(0, 3);
        lcd.print("Buka web utk START");
    }
}
