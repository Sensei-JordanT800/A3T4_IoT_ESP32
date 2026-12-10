/*
 * A3T4 - Control de una tira WS2812B desde el celular a través de la nube
 * Placa: ESP32 DevKit C (simulada en Wokwi), framework Arduino sobre FreeRTOS.
 * Nube: broker MQTT público de HiveMQ. El celular publica una letra y la ESP32 la recibe.
 *
 * Comandos (cada uno se activa y se desactiva enviándolo de nuevo):
 *   B Reversa        -> parpadean en blanco los primeros y últimos 15 LEDs
 *   I Intermitentes  -> parpadean en ámbar los primeros y últimos 15 LEDs
 *   L Izquierda      -> dos LEDs ámbar que se mueven hacia la izquierda
 *   R Derecha        -> dos LEDs ámbar que se mueven hacia la derecha
 *   S Alto           -> encendidos en rojo los primeros y últimos 15 LEDs
 * Estado por defecto: animación de arcoíris (RGB).
 */

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <Adafruit_NeoPixel.h>

// ---------- Tira de LEDs ----------
#define NUM_LEDS  60     // LEDs de la tira
#define PIN_TIRA  18     // Pin de datos (DIN)
#define BORDE     15     // LEDs de cada extremo que usan los comandos

const uint32_t BLANCO = 0xFFFFFF;   // Color en formato 0xRRGGBB
const uint32_t AMBAR  = 0xFF6400;
const uint32_t ROJO   = 0xFF0000;

Adafruit_NeoPixel tira(NUM_LEDS, PIN_TIRA, NEO_GRB + NEO_KHZ800);

// ---------- Red y nube ----------
const char* WIFI_SSID = "Wokwi-GUEST";            // Red WiFi virtual de Wokwi
const char* WIFI_PASS = "";
const char* MQTT_HOST = "broker.hivemq.com";      // Broker público
const uint16_t MQTT_PORT = 1883;
const char* TOPICO_CMD = "itnl/a3t4/jordan/comando";   // El celular publica aquí
const char* TOPICO_EST = "itnl/a3t4/jordan/estado";    // La ESP32 publica su estado

WiFiClient clienteWifi;
PubSubClient mqtt(clienteWifi);

// ---------- Estado compartido entre las dos tareas ----------
const char MODO_RGB = 'X';               // Modo por defecto (arcoíris)
volatile char modoActual = MODO_RGB;     // Lo escribe tareaMQTT y lo lee tareaLEDs

// Nombre legible de cada modo, para el monitor serie y para la nube
const char* nombreModo(char m) {
  switch (m) {
    case 'B': return "B - Reversa";
    case 'I': return "I - Intermitentes";
    case 'L': return "L - Izquierda";
    case 'R': return "R - Derecha";
    case 'S': return "S - Alto";
    default:  return "RGB";
  }
}

// ---------- Colores del arcoíris (igual que en el proyecto anterior) ----------
uint32_t rueda(byte pos) {
  pos = 255 - pos;
  if (pos < 85)  return tira.Color(255 - pos * 3, 0, pos * 3);
  if (pos < 170) { pos -= 85;  return tira.Color(0, pos * 3, 255 - pos * 3); }
  pos -= 170;
  return tira.Color(pos * 3, 255 - pos * 3, 0);
}

// ---------- Funciones de dibujo ----------
// Pinta de un color los primeros y últimos BORDE LEDs
void pintarExtremos(uint32_t color) {
  for (int i = 0; i < NUM_LEDS; i++) {
    if (i < BORDE || i >= NUM_LEDS - BORDE) tira.setPixelColor(i, color);
  }
}

// Dos LEDs ámbar que avanzan por la tira. El LED 0 es el extremo izquierdo (lado de DIN)
void pasoDireccional(bool haciaIzquierda) {
  tira.clear();
  int pos = (millis() / 40) % NUM_LEDS;                        // Avanza una posición cada 40 ms
  int cabeza = haciaIzquierda ? (NUM_LEDS - 1 - pos) : pos;    // LED que va al frente
  int cola   = haciaIzquierda ? cabeza + 1 : cabeza - 1;       // LED que lo sigue
  tira.setPixelColor(cabeza, AMBAR);
  if (cola >= 0 && cola < NUM_LEDS) tira.setPixelColor(cola, AMBAR);
}

// ---------- Lógica de comandos ----------
// Si el comando ya estaba activo, se desactiva y vuelve el arcoíris
void cambiarModo(char comando) {
  if (modoActual == comando) modoActual = MODO_RGB;
  else modoActual = comando;
  Serial.print("Modo: ");
  Serial.println(nombreModo(modoActual));
  mqtt.publish(TOPICO_EST, nombreModo(modoActual), true);   // Informa el estado a la nube
}

// Se ejecuta cada vez que llega un mensaje al tópico de comandos
void alRecibirMensaje(char* topico, byte* datos, unsigned int largo) {
  for (unsigned int i = 0; i < largo; i++) {
    char c = toupper((char)datos[i]);            // Acepta mayúsculas y minúsculas
    if (c == 'B' || c == 'I' || c == 'L' || c == 'R' || c == 'S') {
      cambiarModo(c);
      return;
    }
  }
}

// ---------- Conexión WiFi y MQTT ----------
void conectarWiFi() {
  Serial.print("Conectando a WiFi");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);           // Canal 6, el de Wokwi-GUEST
  while (WiFi.status() != WL_CONNECTED) {
    vTaskDelay(pdMS_TO_TICKS(500));
    Serial.print(".");
  }
  Serial.println(" conectado");
}

void conectarMQTT() {
  while (!mqtt.connected()) {
    String id = "a3t4-esp32-" + String(random(0xFFFF), HEX);   // Identificador único
    Serial.print("Conectando a MQTT... ");
    if (mqtt.connect(id.c_str())) {
      Serial.println("conectado");
      mqtt.subscribe(TOPICO_CMD);                                // Escucha los comandos
      mqtt.publish(TOPICO_EST, nombreModo(modoActual), true);
    } else {
      Serial.print("falló, código ");
      Serial.println(mqtt.state());
      vTaskDelay(pdMS_TO_TICKS(3000));
    }
  }
}

// ---------- Tarea 1: red y nube ----------
void tareaMQTT(void* parametros) {
  conectarWiFi();
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(alRecibirMensaje);
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) conectarWiFi();
    if (!mqtt.connected()) conectarMQTT();
    mqtt.loop();                                  // Atiende los mensajes entrantes
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ---------- Tarea 2: animaciones de la tira ----------
void tareaLEDs(void* parametros) {
  uint8_t desplazamiento = 0;                     // Avance del arcoíris
  for (;;) {
    bool encendido = (millis() / 400) % 2 == 0;   // Parpadeo: 400 ms encendido, 400 ms apagado
    switch (modoActual) {
      case 'B': tira.clear(); if (encendido) pintarExtremos(BLANCO); break;
      case 'I': tira.clear(); if (encendido) pintarExtremos(AMBAR);  break;
      case 'L': pasoDireccional(true);  break;
      case 'R': pasoDireccional(false); break;
      case 'S': tira.clear(); pintarExtremos(ROJO); break;
      default:                                    // Arcoíris por defecto
        for (int i = 0; i < NUM_LEDS; i++) {
          tira.setPixelColor(i, rueda(((i * 256 / NUM_LEDS) + desplazamiento) & 255));
        }
        desplazamiento += 3;
    }
    tira.show();                                  // Envía los colores a la tira
    vTaskDelay(pdMS_TO_TICKS(20));                // Cede la CPU 20 ms
  }
}

void setup() {
  Serial.begin(115200);
  tira.begin();
  tira.setBrightness(80);
  tira.show();                                    // Tira apagada al inicio

  // Función, nombre, pila (bytes), parámetro, prioridad, handle
  xTaskCreate(tareaLEDs, "LEDs", 4096, NULL, 2, NULL);
  xTaskCreate(tareaMQTT, "MQTT", 8192, NULL, 1, NULL);
}

void loop() {
  vTaskDelay(pdMS_TO_TICKS(1000));                // Las dos tareas hacen todo el trabajo
}