/*
  Detector de queda - ESP8266 (ESP-M3) + MPU6050 + alerta no Telegram + pagina web

  Ligacoes (I2C):
    MPU6050 SDA -> GPIO4
    MPU6050 SCL -> GPIO2   (precisa de pull-up de 4,7 kohm ao 3,3 V; GPIO2 deve estar em HIGH no boot)
    VCC -> 3,3 V  |  GND -> GND  |  AD0 -> GND (endereco 0x68)

  Bibliotecas: Adafruit MPU6050, Adafruit BusIO, Adafruit Unified Sensor
  Placa: pacote "esp8266" -> Generic ESP8266 Module

  Pagina web: abra no navegador o IP mostrado no Serial Monitor (115200),
  com o celular/PC na mesma rede Wi-Fi do ESP8266.
*/

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <WiFiClientSecure.h>
#include <ESP8266HTTPClient.h>
#include <Wire.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>

// ---------- CONFIGURE AQUI ----------
const char* WIFI_SSID = "UNIJORGE";
const char* WIFI_PASS = "";
const char* BOT_TOKEN = "8576639180:AAEN9a0bhUzOEgnTrXOC-mYZX8gcq_E6lQo";
const char* CHAT_ID   = "8554257304";
// ------------------------------------

#define SDA_PIN 4
#define SCL_PIN 2

const float LIMITE_IMPACTO = 20.0;             // m/s^2
const float LIMITE_GIRO = 4.0;                 // rad/s
const unsigned long INTERVALO_ALERTA = 30000;  // minimo entre mensagens (ms)
const unsigned long TEMPO_QUEDA_NA_TELA = 5000; // quanto tempo a pagina mostra "QUEDA" (ms)
const unsigned long INTERVALO_LEITURA = 100;   // ms

Adafruit_MPU6050 mpu;
ESP8266WebServer server(80);

sensors_event_t a, g, temp;
float impacto = 0, girada = 0;

unsigned long ultimaLeitura = 0;
unsigned long ultimoAlerta = 0;
bool jaAlertou = false;
unsigned long quedaAteQue = 0;
bool emQueda = false;
bool sensorOk = false;
unsigned long ultimaTentativaSensor = 0;

const char PAGINA[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="pt-br">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Detector de queda</title>
<style>
  body{font-family:Arial,sans-serif;background:#f2f4f7;margin:0;padding:16px;color:#222}
  .card{max-width:420px;margin:0 auto 12px;background:#fff;border-radius:10px;padding:16px;box-shadow:0 1px 4px rgba(0,0,0,.15)}
  h1{font-size:20px;margin:0 0 12px}
  .status{font-size:22px;font-weight:bold;text-align:center;padding:14px;border-radius:8px;background:#d9f2e0;color:#17652e}
  .status.queda{background:#fbd9d9;color:#a11}
  table{width:100%;border-collapse:collapse}
  td{padding:5px 0;border-bottom:1px solid #eee}
  td:last-child{text-align:right;font-variant-numeric:tabular-nums}
  button{width:100%;padding:12px;font-size:16px;border:0;border-radius:8px;background:#2a7de1;color:#fff;cursor:pointer}
  button:disabled{background:#9bb9e0}
  #msg{margin-top:8px;text-align:center;font-size:14px;min-height:18px}
</style>
</head>
<body>
<div class="card">
  <h1>Detector de queda</h1>
  <div id="status" class="status">Aguardando...</div>
</div>
<div class="card">
  <table>
    <tr><td>Aceleracao X / Y / Z (m/s&sup2;)</td><td id="acc">-</td></tr>
    <tr><td>Giroscopio X / Y / Z (rad/s)</td><td id="gyr">-</td></tr>
    <tr><td>Impacto total (m/s&sup2;)</td><td id="imp">-</td></tr>
    <tr><td>Giro total (rad/s)</td><td id="giro">-</td></tr>
    <tr><td>Temperatura (&deg;C)</td><td id="tmp">-</td></tr>
    <tr><td>Ultimo alerta enviado</td><td id="ult">-</td></tr>
    <tr><td>Sinal Wi-Fi (dBm)</td><td id="rssi">-</td></tr>
  </table>
</div>
<div class="card">
  <button id="btn" onclick="teste()">Enviar mensagem de teste ao Telegram</button>
  <div id="msg"></div>
</div>
<script>
function f(v){return Number(v).toFixed(1)}
async function atualiza(){
  try{
    const r=await fetch('/dados'); const d=await r.json();
    const s=document.getElementById('status');
    s.textContent=!d.sensor?'Sensor MPU6050 nao conectado':(d.queda?'QUEDA DETECTADA!':'Tudo normal');
    s.className='status'+(d.sensor&&d.queda?' queda':'');
    document.getElementById('acc').textContent=f(d.ax)+' / '+f(d.ay)+' / '+f(d.az);
    document.getElementById('gyr').textContent=f(d.gx)+' / '+f(d.gy)+' / '+f(d.gz);
    document.getElementById('imp').textContent=f(d.impacto);
    document.getElementById('giro').textContent=f(d.giro);
    document.getElementById('tmp').textContent=f(d.temp);
    document.getElementById('ult').textContent=d.ultimo<0?'nenhum':('ha '+d.ultimo+' s');
    document.getElementById('rssi').textContent=d.rssi;
  }catch(e){
    document.getElementById('status').textContent='Sem conexao com o ESP8266';
  }
}
async function teste(){
  const b=document.getElementById('btn'), m=document.getElementById('msg');
  b.disabled=true; m.textContent='Enviando...';
  try{
    const r=await fetch('/teste'); const d=await r.json();
    m.textContent=d.ok?'Mensagem enviada!':'Falha ao enviar (veja token e chat_id)';
  }catch(e){ m.textContent='Erro de comunicacao'; }
  b.disabled=false;
}
setInterval(atualiza,1000); atualiza();
</script>
</body>
</html>
)rawliteral";

bool queda(float imp, float gir) {
  return (imp >= LIMITE_IMPACTO || gir >= LIMITE_GIRO);
}

String urlEncode(const String &s) {
  String out;
  const char *hex = "0123456789ABCDEF";
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += c;
    } else {
      out += '%';
      out += hex[((uint8_t)c >> 4) & 0x0F];
      out += hex[(uint8_t)c & 0x0F];
    }
  }
  return out;
}

bool enviaTelegram(const String &texto) {
  if (WiFi.status() != WL_CONNECTED) return false;

  BearSSL::WiFiClientSecure client;
  client.setInsecure();              // nao valida o certificado (simples, menos seguro)
  client.setBufferSizes(1024, 512);  // economiza RAM

  HTTPClient http;
  String url = String("https://api.telegram.org/bot") + BOT_TOKEN + "/sendMessage";
  if (!http.begin(client, url)) return false;

  http.setTimeout(8000);
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  String corpo = String("chat_id=") + CHAT_ID + "&text=" + urlEncode(texto);
  int code = http.POST(corpo);
  Serial.printf("Telegram HTTP: %d\n", code);
  http.end();
  return code == 200;
}

void handleRaiz() {
  server.send_P(200, "text/html; charset=utf-8", PAGINA);
}

void handleDados() {
  long ultimo = jaAlertou ? (long)((millis() - ultimoAlerta) / 1000) : -1;
  String json = "{";
  json += "\"sensor\":" + String(sensorOk ? "true" : "false") + ",";
  json += "\"ax\":" + String(a.acceleration.x, 2) + ",";
  json += "\"ay\":" + String(a.acceleration.y, 2) + ",";
  json += "\"az\":" + String(a.acceleration.z, 2) + ",";
  json += "\"gx\":" + String(g.gyro.x, 2) + ",";
  json += "\"gy\":" + String(g.gyro.y, 2) + ",";
  json += "\"gz\":" + String(g.gyro.z, 2) + ",";
  json += "\"temp\":" + String(temp.temperature, 1) + ",";
  json += "\"impacto\":" + String(impacto, 2) + ",";
  json += "\"giro\":" + String(girada, 2) + ",";
  json += "\"queda\":" + String(emQueda ? "true" : "false") + ",";
  json += "\"ultimo\":" + String(ultimo) + ",";
  json += "\"rssi\":" + String(WiFi.RSSI());
  json += "}";
  server.send(200, "application/json", json);
}

void handleTeste() {
  bool ok = enviaTelegram("Mensagem de teste do detector de queda.");
  server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

void setup() {
  Serial.begin(115200);
  Serial.println();
  Serial.println("Detector de queda");

  Wire.begin(SDA_PIN, SCL_PIN);

  sensorOk = mpu.begin(0x68, &Wire);
  if (sensorOk) {
    Serial.println("MPU6050 OK");
  } else {
    Serial.println("MPU6050 nao encontrado (segue sem sensor; nova tentativa a cada 5 s)");
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Conectando ao WiFi");
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 20000) {
    delay(250);
    Serial.print(".");
    yield();
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("WiFi OK. Abra no navegador: http://");
    Serial.println(WiFi.localIP());
    enviaTelegram("Detector de queda online.");
  } else {
    Serial.println("WiFi nao conectou (a pagina e os alertas nao vao funcionar)");
  }

  server.on("/", handleRaiz);
  server.on("/dados", handleDados);
  server.on("/teste", handleTeste);
  server.begin();
}

void loop() {
  server.handleClient();

  unsigned long agora = millis();

  if (!sensorOk) {
    if (agora - ultimaTentativaSensor >= 5000) {
      ultimaTentativaSensor = agora;
      sensorOk = mpu.begin(0x68, &Wire);
      Serial.println(sensorOk ? "MPU6050 conectado!" : "MPU6050 ainda nao encontrado");
    }
    return;
  }

  if (agora - ultimaLeitura < INTERVALO_LEITURA) return;
  ultimaLeitura = agora;

  mpu.getEvent(&a, &g, &temp);

  impacto = sqrt(a.acceleration.x * a.acceleration.x +
                 a.acceleration.y * a.acceleration.y +
                 a.acceleration.z * a.acceleration.z);
  girada = sqrt(g.gyro.x * g.gyro.x +
                g.gyro.y * g.gyro.y +
                g.gyro.z * g.gyro.z);

  if (queda(impacto, girada)) {
    emQueda = true;
    quedaAteQue = agora + TEMPO_QUEDA_NA_TELA;

    if (!jaAlertou || agora - ultimoAlerta >= INTERVALO_ALERTA) {
      jaAlertou = true;
      ultimoAlerta = agora;
      String msg = "ALERTA: queda detectada! Impacto: " + String(impacto, 1) +
                   " m/s2, giro: " + String(girada, 1) + " rad/s";
      Serial.println(msg);
      enviaTelegram(msg);  // bloqueia por 1 a 3 s
    }
  }

  if (emQueda && (long)(millis() - quedaAteQue) >= 0) emQueda = false;
}
