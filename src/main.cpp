#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Configuracion inicial de red para conexion inalambrica a ESP32 y al broker de MQTT
const char* WIFI_SSID     = "NOMBRE_DE_RED_PERSONAL";
const char* WIFI_PASSWORD = "PASSWORD_DE_LA_RED";
const char* MQTT_SERVER   = "DIR_IP_DEL_BROKER_MQTT";
constexpr uint16_t MQTT_PORT = 1883;

// topics MQTT para telemetría y configuración de parámetros
const char* TOPIC_TELEMETRIA  = "escritorio/estado";
const char* TOPIC_CONFIG_LUZ  = "escritorio/luz/config";
const char* TOPIC_CONFIG_POMO = "escritorio/pomodoro/config";

// Definición de pines y parámetros de control para hardware
constexpr uint8_t PIN_SENSOR_LDR = 34; // ADC1_CH6 - Módulo KY-018
constexpr uint8_t PIN_POT_POMO   = 35; // ADC1_CH7 - Potenciómetro B10K
constexpr uint8_t PIN_PWM_LED    = 25; // Salida PWM hacia Gate del IRLZ44N

constexpr uint8_t PIN_SEM_VERDE  = 14; // LED Verde (Trabajo)
constexpr uint8_t PIN_SEM_AMAR   = 27; // LED Amarillo (Alerta)
constexpr uint8_t PIN_SEM_ROJO   = 26; // LED Rojo (Descanso)

constexpr uint8_t  PWM_CHANNEL    = 0;
constexpr uint32_t PWM_FREQ_HZ    = 5000;
constexpr uint8_t  PWM_RES_BITS   = 12;
constexpr float    PWM_MAX_VAL    = 4095.0f;

constexpr uint8_t    ADC_SAMPLES       = 16;
constexpr TickType_t CONTROL_PERIOD_MS = 20;   // Fs = 50 Hz (Ts = 0.020 s)
constexpr TickType_t COMMS_PERIOD_MS   = 50;   // Ciclo de red y potenciómetro
constexpr float      TS_SEC            = 0.020f;

// Structs para mantener el estado del sistema y sincronización entre tareas
portMUX_TYPE stateMux = portMUX_INITIALIZER_UNLOCKED;

// Enumeración de fases del ciclo Pomodoro
enum PomoPhase : uint8_t {
    PHASE_OFF  = 0,
    PHASE_WORK = 1,
    PHASE_WARN = 2,
    PHASE_REST = 3
};

struct SystemState {
    // Control PI de iluminaicón
    float setpointADC = 3550.0f;
    float kp          = 3.50f;
    float ki          = 12.00f;
    float adcFiltered = 0.0f;
    float error       = 0.0f;
    float pwmOutput   = 0.0f;

    // Subsistema Pomodoro y Potenciómetro
    bool      pomoActive       = false;
    bool      showGreenInWork  = true;
    uint32_t  workDurationSec  = 25 * 60; // 25 min por defecto
    uint32_t  warnDurationSec  = 5 * 60;  // Alerta 5 min antes de terminar trabajo
    uint32_t  restDurationSec  = 5 * 60;  // 5 min descanso
    uint32_t  remainingSec     = 0;
    PomoPhase currentPhase     = PHASE_OFF;
    uint8_t   potMappedValue   = 1;       // Valor mapeado 1 - 60 desde pot B10K
} sysState;

WiFiClient espClient;
PubSubClient mqttClient(espClient);

// Función para leer el valor del ADC con filtrado por promedio de múltiples muesrtas
float leerADCFiltrado(uint8_t pin) {
    uint32_t acum = 0;
    for (uint8_t i = 0; i < ADC_SAMPLES; i++) {
        acum += analogRead(pin);
    }
    return static_cast<float>(acum) / static_cast<float>(ADC_SAMPLES);
}

// Función para actualizar los LEDs del semáforo según la fase actual del Pomodoro
void actualizarSalidasSemaforo(PomoPhase fase, bool mostrarVerde) {
    switch (fase) {
        case PHASE_WORK:
            digitalWrite(PIN_SEM_VERDE, mostrarVerde ? HIGH : LOW);
            digitalWrite(PIN_SEM_AMAR,  LOW);
            digitalWrite(PIN_SEM_ROJO,  LOW);
            break;
        case PHASE_WARN:
            digitalWrite(PIN_SEM_VERDE, LOW);
            digitalWrite(PIN_SEM_AMAR,  HIGH);
            digitalWrite(PIN_SEM_ROJO,  LOW);
            break;
        case PHASE_REST:
            digitalWrite(PIN_SEM_VERDE, LOW);
            digitalWrite(PIN_SEM_AMAR,  LOW);
            digitalWrite(PIN_SEM_ROJO,  HIGH);
            break;
        case PHASE_OFF:
        default:
            digitalWrite(PIN_SEM_VERDE, LOW);
            digitalWrite(PIN_SEM_AMAR,  LOW);
            digitalWrite(PIN_SEM_ROJO,  LOW);
            break;
    }
}

// Función de callback para recibir mensajes MQTT y actualizar parámetros del sistema
void mqttCallback(char* topic, byte* payload, unsigned int length) {
    StaticJsonDocument<384> doc;
    DeserializationError err = deserializeJson(doc, payload, length);
    if (err) return;

    String topico(topic);

    if (topico == TOPIC_CONFIG_LUZ) {
        portENTER_CRITICAL(&stateMux);
        if (doc.containsKey("setpoint")) {
            sysState.setpointADC = constrain(doc["setpoint"].as<float>(), 0.0f, 4095.0f);
        }
        if (doc.containsKey("kp")) {
            sysState.kp = max(0.0f, doc["kp"].as<float>());
        }
        if (doc.containsKey("ki")) {
            sysState.ki = max(0.0f, doc["ki"].as<float>());
        }
        portEXIT_CRITICAL(&stateMux);
    }
    else if (topico == TOPIC_CONFIG_POMO) {
        portENTER_CRITICAL(&stateMux);
        bool activar = doc["active"] | false;
        sysState.pomoActive = activar;

        if (activar) {
            uint32_t wSec = doc["workSec"] | (25 * 60);
            uint32_t aSec = doc["warnSec"] | (5 * 60);
            uint32_t rSec = doc["restSec"] | (5 * 60);

            sysState.workDurationSec = max<uint32_t>(1, wSec);
            sysState.warnDurationSec = min<uint32_t>(aSec, sysState.workDurationSec);
            sysState.restDurationSec = max<uint32_t>(1, rSec);
            sysState.showGreenInWork = doc["showGreen"] | true;

            sysState.remainingSec = sysState.workDurationSec;
            sysState.currentPhase = (sysState.remainingSec <= sysState.warnDurationSec && sysState.warnDurationSec > 0)
                                    ? PHASE_WARN : PHASE_WORK;
        } else {
            sysState.currentPhase = PHASE_OFF;
            sysState.remainingSec = 0;
        }
        portEXIT_CRITICAL(&stateMux);
    }
}

// Retomando el caracter determinista de mi proyecto, la tarea de control PI se ejecuta en el Core 1 del ESP32, 
// mientras que la tarea de Pomodoro y comunicaciones MQTT/Serial se ejecuta en el Core 0. 
//Esto permite una separación clara de responsabilidades y un mejor rendimiento de mi ssistema.
void taskControlPI(void *pvParameters) {
    TickType_t xLastWakeTime = xTaskGetTickCount();
    float integralAcum = 0.0f;

    for (;;) {
        float adcActual = leerADCFiltrado(PIN_SENSOR_LDR);

        float sp, kp, ki;
        portENTER_CRITICAL(&stateMux);
        sp = sysState.setpointADC;
        kp = sysState.kp;
        ki = sysState.ki;
        portEXIT_CRITICAL(&stateMux);

        // Polaridad inversa del KY-018: más oscuro, mayor ADC
        float error = adcActual - sp;
        float pTerm = kp * error;
        float iCandidato = integralAcum + (ki * TS_SEC * error);
        float uNoSaturada = pTerm + iCandidato;

        // Saturación y Anti-Windup
        // El windup es un fenómeno que ocurre en controladores PI cuando la salida del controlador se satura 
        // y entonces el término integral sigue acumulándose, lo que puede llevar a un comportamiento no deseado. 
        // Para evitar esto, implemento una estrategia de anti-windup que limita la acumulación del término 
        // integral cuando la salida está saturada.
        float uSaturada = constrain(uNoSaturada, 0.0f, PWM_MAX_VAL);
        bool saturadoArriba = (uNoSaturada > PWM_MAX_VAL) && (error > 0.0f);
        bool saturadoAbajo  = (uNoSaturada < 0.0f)        && (error < 0.0f);

        if (!saturadoArriba && !saturadoAbajo) {
            integralAcum = iCandidato;
        }

        ledcWrite(PWM_CHANNEL, static_cast<uint32_t>(uSaturada + 0.5f));

        portENTER_CRITICAL(&stateMux);
        sysState.adcFiltered = adcActual;
        sysState.error       = error;
        sysState.pwmOutput   = uSaturada;
        portEXIT_CRITICAL(&stateMux);

        vTaskDelayUntil(&xLastWakeTime, pdMS_TO_TICKS(CONTROL_PERIOD_MS));
    }
}

// Tarea de Pomodoro y comunicaciones MQTT/Serial, ejecutada en el Core 0 del ESP32
void taskPomodoroYComms(void *pvParameters) {
    uint32_t ultimoTickSegundo = millis();
    uint32_t ultimoTelemetria  = millis();
    uint32_t ultimoIntentoWiFi = 0;
    uint32_t ultimoIntentoMQTT = 0;
    float    potRawAnterior    = -100.0f;

    for (;;) {
        uint32_t ahora = millis();

        // Lectura del potenciómetro B10K con banda muerta para evitar ruido en el valor mapeado
        float potRaw = leerADCFiltrado(PIN_POT_POMO);
        if (fabs(potRaw - potRawAnterior) > 35.0f) {
            potRawAnterior = potRaw;
            uint8_t mapeado = static_cast<uint8_t>(map(static_cast<long>(potRaw), 0, 4095, 1, 60));
            mapeado = constrain(mapeado, 1, 60);
            portENTER_CRITICAL(&stateMux);
            sysState.potMappedValue = mapeado;
            portEXIT_CRITICAL(&stateMux);
        }

        // Máquina de estados Pomodoro (resolución de 1 segundo)
        if (ahora - ultimoTickSegundo >= 1000) {
            ultimoTickSegundo += 1000;

            portENTER_CRITICAL(&stateMux);
            if (sysState.pomoActive) {
                if (sysState.remainingSec > 0) {
                    sysState.remainingSec--;
                }

                if (sysState.currentPhase == PHASE_WORK || sysState.currentPhase == PHASE_WARN) {
                    if (sysState.remainingSec == 0) {
                        sysState.currentPhase = PHASE_REST;
                        sysState.remainingSec = sysState.restDurationSec;
                    } else if (sysState.remainingSec <= sysState.warnDurationSec && sysState.warnDurationSec > 0) {
                        sysState.currentPhase = PHASE_WARN;
                    } else {
                        sysState.currentPhase = PHASE_WORK;
                    }
                } else if (sysState.currentPhase == PHASE_REST) {
                    if (sysState.remainingSec == 0) {
                        sysState.remainingSec = sysState.workDurationSec;
                        sysState.currentPhase = (sysState.remainingSec <= sysState.warnDurationSec && sysState.warnDurationSec > 0)
                                                ? PHASE_WARN : PHASE_WORK;
                    }
                }
            } else {
                sysState.currentPhase = PHASE_OFF;
                sysState.remainingSec = 0;
            }
            portEXIT_CRITICAL(&stateMux);
        }

        PomoPhase faseActual;
        bool verdeHabilitado;
        portENTER_CRITICAL(&stateMux);
        faseActual      = sysState.currentPhase;
        verdeHabilitado = sysState.showGreenInWork;
        portEXIT_CRITICAL(&stateMux);
        actualizarSalidasSemaforo(faseActual, verdeHabilitado);

        // Comandos rápidos por Monitor Serie
        if (Serial.available() > 0) {
            char cmd = toupper(Serial.read());
            float val = Serial.parseFloat();
            portENTER_CRITICAL(&stateMux);
            if (cmd == 'S' && val >= 0.0f && val <= 4095.0f) sysState.setpointADC = val;
            else if (cmd == 'P' && val >= 0.0f) sysState.kp = val;
            else if (cmd == 'I' && val >= 0.0f) sysState.ki = val;
            portEXIT_CRITICAL(&stateMux);
            while (Serial.available() > 0) Serial.read();
        }

        // Reconexión automática Wi-Fi y gestión no bloqueante de MQTT
        if (WiFi.status() != WL_CONNECTED) {
            if (ahora - ultimoIntentoWiFi > 8000) {
                ultimoIntentoWiFi = ahora;
                WiFi.disconnect();
                WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
                WiFi.setTxPower(WIFI_POWER_11dBm);
            }
        } else {
            if (!mqttClient.connected()) {
                if (ahora - ultimoIntentoMQTT > 4000) {
                    ultimoIntentoMQTT = ahora;
                    if (mqttClient.connect("ESP32_Escritorio_Adaptativo")) {
                        mqttClient.subscribe(TOPIC_CONFIG_LUZ);
                        mqttClient.subscribe(TOPIC_CONFIG_POMO);
                    }
                }
            } else {
                mqttClient.loop();
            }
        }

        // Aquí se hace la publicación de telemetría y diagnóstico en consola cada 500 ms
        if (ahora - ultimoTelemetria >= 500) {
            ultimoTelemetria = ahora;

            SystemState copia;
            portENTER_CRITICAL(&stateMux);
            copia = sysState;
            portEXIT_CRITICAL(&stateMux);

            float dutyPct = (copia.pwmOutput / PWM_MAX_VAL) * 100.0f;

            StaticJsonDocument<256> doc;
            doc["sp"]      = round(copia.setpointADC);
            doc["adc"]     = round(copia.adcFiltered);
            doc["pwm"]     = round(dutyPct * 10.0f) / 10.0f;
            doc["pot"]     = copia.potMappedValue;
            doc["pomoAct"] = copia.pomoActive;
            doc["phase"]   = static_cast<uint8_t>(copia.currentPhase);
            doc["remSec"]  = copia.remainingSec;

            char buffer[256];
            serializeJson(doc, buffer);

            if (mqttClient.connected()) {
                mqttClient.publish(TOPIC_TELEMETRIA, buffer);
            }

            String wifiInfo = (WiFi.status() == WL_CONNECTED)
                              ? WiFi.localIP().toString()
                              : ("OFF(" + String(WiFi.status()) + ")");
            String mqttInfo = mqttClient.connected()
                              ? "OK"
                              : ("ERR(" + String(mqttClient.state()) + ")");

            Serial.printf("WiFi:%s | MQTT:%s | ADC:%.0f | PWM:%.1f%% | Pot:%u\n",
                          wifiInfo.c_str(), mqttInfo.c_str(),
                          copia.adcFiltered, dutyPct, copia.potMappedValue);
        }

        vTaskDelay(pdMS_TO_TICKS(COMMS_PERIOD_MS));
    }
}

// bucle para Arduino, que en este caso no hace nada ya que las tareas se ejecutan con FreeRTOS :D
void setup() {
    Serial.begin(115200);
    delay(200);

    pinMode(PIN_SEM_VERDE, OUTPUT);
    pinMode(PIN_SEM_AMAR,  OUTPUT);
    pinMode(PIN_SEM_ROJO,  OUTPUT);
    actualizarSalidasSemaforo(PHASE_OFF, false);

    analogReadResolution(12);
    analogSetPinAttenuation(PIN_SENSOR_LDR, ADC_11db);
    analogSetPinAttenuation(PIN_POT_POMO,   ADC_11db);

    ledcSetup(PWM_CHANNEL, PWM_FREQ_HZ, PWM_RES_BITS);
    ledcAttachPin(PIN_PWM_LED, PWM_CHANNEL);
    ledcWrite(PWM_CHANNEL, 0);

    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    WiFi.setTxPower(WIFI_POWER_11dBm);

    mqttClient.setServer(MQTT_SERVER, MQTT_PORT);
    mqttClient.setCallback(mqttCallback);

    xTaskCreatePinnedToCore(taskControlPI, "Control_PI", 4096, nullptr, 3, nullptr, 1);
    xTaskCreatePinnedToCore(taskPomodoroYComms, "Pomodoro_MQTT", 6144, nullptr, 1, nullptr, 0);
}

void loop() {
    vTaskDelete(nullptr);
}