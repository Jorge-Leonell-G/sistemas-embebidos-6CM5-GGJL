# Sistema embebido de iluminación adaptativa con controlador PI y Semáforo Pomodoro con ESP32
## Escuela Superior de Cómputo - IPN
### Sistemas Embebidos 6CM5
Sistema embebido en lazo cerrado desarrollado sobre el microcontrolador **ESP32-WROOM-32D** con **FreeRTOS** para regular de forma autónoma la iluminancia sobre un área de trabajo de aproximadamente 21.6 x 27.9 cm e integrar un temporizador visual Pomodoro con supervisión IoT bidireccional mediante **MQTT** y **Node-RED**.

## Arquitectura y Características Principales

* **Control PI determinista en tiempo real (Core 1):** Lazo cerrado ejecutado con periodo fijo mediante `vTaskDelayUntil`), sobremuestreo de 16 lecturas analógicas, algoritmo PI discreto con integración condicional (*anti-windup*) y modulación PWM de 12 bits a 5 kHz por hardware (`LEDC`).
* **Concurrencia y comunicaciones no bloqueantes (Core 0):** Lectura filtrada del potenciómetro físico `B10K` con banda muerta, máquina de estados del semáforo Pomodoro con resolución de 1 s y cliente Wi-Fi/MQTT serializado en JSON con reconexión automática.
* **Aislamiento óptico y eléctrico:** Uso exclusivo de canales `ADC1` para evitar conflictos con el transceptor Wi-Fi, barrera física entre los LEDs blancos y el sensor KY-018 para garantizar retroalimentación reflejada, y etapa de potencia *low-side* con MOSFET de nivel lógico `IRLZ44N` alimentada desde el bus USB (`VIN`).
* **Interfaz web en modo oscuro (Node-RED):** Panel interactivo (`http://127.0.0.1:1880/ui`) con ajuste porcentual de iluminación objetivo (`0 % – 100 %`), medidores en vivo, gráfica de respuesta temporal (`Setpoint` vs. `ADC Medido`) y control de intervalos Pomodoro.

## Asignación de pines (`src/main.cpp`)

| Etapa / Componente | Pin ESP32 | Periférico / Modo | Especificación eléctrica y funcional |
| :--- | :---: | :--- | :--- |
| Sensor óptico KY-018 (LDR) | `GPIO 34` | `ADC1_CH6` (Entrada) | Divisor a 3.3 V con polaridad inversa. |
| Potenciómetro `B10K` | `GPIO 35` | `ADC1_CH7` (Entrada) | Ajuste manual de intervalos (1 a 60 min/s) alimentado a 3.3 V. |
| Etapa LEDs blancos (Escritorio) | `GPIO 25` | `LEDC PWM` (5 kHz) | Dispara la compuerta del MOSFET `IRLZ44N` para 2 ramas paralelas de LEDs. |
| Semáforo Pomodoro — Verde | `GPIO 14` | Salida digital (`3.3 V`) | Indica fase de trabajo enfocado (`PHASE_WORK`). |
| Semáforo Pomodoro — Amarillo | `GPIO 27` | Salida digital (`3.3 V`) | Indica fase de alerta previa al descanso (`PHASE_WARN`). |
| Semáforo Pomodoro — Rojo | `GPIO 26` | Salida digital (`3.3 V`) | Indica fase de descanso (`PHASE_REST`). |

![Diagrama de conexiones](wokwi/wokwi-diagram.png)

> **Nota de hardware:** En el diagrama lógico de Wokwi los LEDs blancos se representan directamente sobre `GPIO 25` por disponibilidad de catálogo; en el prototipo físico dicho pin gobierna la compuerta del MOSFET **IRLZ44N** para conmutar la corriente de carga sin exigir potencia al microcontrolador.

## Estructura del Repositorio

```text
├── Makefile                  # Automatización de compilación, carga y ejecución
├── platformio.ini            # Configuración de placa (esp32dev) y librerías (PubSubClient, ArduinoJson)
├── README.md                 # Documentación técnica y protocolos de operación
├── src/
│   └── main.cpp              # Firmware multinúcleo en C++ / FreeRTOS
├── nodered/
│   └── flujo_escritorio.json # Flujo exportado de Node-RED Dashboard
└── docs/
    └── diagrama_wokwi.png    # Diagrama de conexiones del prototipo
```

## Requisitos Previos (Configuración Inicial)

1. **Entorno de compilación:** PlatformIO CLI (o extensión en VS Code) y utilidad `make` instalada en el sistema.
2. **Servidor local Node-RED:** Node.js junto con `node-red` y el paquete `@flowfuse/node-red-dashboard` instalados globalmente. Importar `nodered/flujo_escritorio.json` desde el editor (`Ctrl + I`) y presionar **Instanciar** (*Deploy*).
3. **Bróker MQTT (Eclipse Mosquitto):** Configurado en el puerto `1883` aceptando conexiones desde la red local (añadiendo `listener 1883 0.0.0.0` y `allow_anonymous true` en `mosquitto.conf`, con regla de entrada permitida en el Firewall de Windows).

## Comandos Rápidos (`Makefile`)

Ejecutar desde la raíz del proyecto:

* `make build` — Compila el firmware del ESP32 sin cargar a la placa.
* `make upload PORT=COM12` — Compila y carga el binario en el puerto serie especificado.
* `make monitor PORT=COM12` — Abre el Monitor Serie a `115200` baudios.
* `make flash PORT=COM12` — Ejecuta la carga del firmware seguida inmediatamente del Monitor Serie.
* `make ui` — Inicia el servidor local de Node-RED (`http://127.0.0.1:1880/ui`).
* `make clean` — Elimina los archivos temporales de compilación.

---

## Guía de Operación: Inicio y Cierre Seguro

Respetar la siguiente secuencia evita fallos de enlace inalámbrico (`MQTT:ERR`), corrupción de flujos en Node-RED y cortocircuitos al manipular las protoboards.

### Protocolo de inicio seguro para el encendido

1. **Inspección física previa (sin energía):**
   Antes de conectar el cable USB, verifique visualmente que los rieles de 3.3 V y 5 V (`VIN`) estén aislados entre sí, que no existan puentes sueltos tras el transporte y que la barrera óptica entre el módulo KY-018 y los LEDs blancos permanezca firme.
2. **Activar la zona inalámbrica móvil (2.4 GHz):**
   En Windows, abra **Configuración -> Red e Internet -> Zona con cobertura inalámbrica móvil**, confirme que la banda de red esté configurada en **2,4 GHz** (coincidiendo con `WIFI_SSID` en `src/main.cpp`) y cambie el interruptor superior a **Activado**.
3. **Verificar el servicio Mosquitto Broker:**
   Presione `Win + R`, ejecute `services.msc` y compruebe que **Mosquitto Broker** aparezca con el estado **En ejecución** (si está detenido, haga clic derecho sobre él y seleccione **Iniciar**).
4. **Arrancar Node-RED y abrir la interfaz web:**
   Abra una terminal estándar (sin permisos de administrador para conservar el perfil de usuario), y ejecute:
   ```bash
   make ui
   ```
   *(o directamente `node-red`)*. Cuando aparezca `Server now running at http://127.0.0.1:1880/`, abra **`http://127.0.0.1:1880/ui`** en el navegador y asegurese de que los nodos MQTT muestren el indicador verde `conectado`.
5. **Energizar el ESP32:**
   Conecte el cable USB-C del ESP32 a la computadora. En menos de 10 segundos el microcontrolador se asociará a la red Wi-Fi, se enlazará con el broker (`MQTT:OK`) e iniciará tanto la regulación lumínica a 50 Hz como la actualización en vivo de los medidores.

### Protocolo de cierre seguro para apagado y desconexión

1. **Apagar las cargas activas desde la interfaz:**
   En `http://127.0.0.1:1880/ui`, desactive el interruptor **Activar función Pomodoro**  y deslice **Luz Objetivo** hasta `0%` para llevar el ciclo de trabajo PWM a `0.0 %` antes de cortar la alimentación.
2. **Desenergizar el hardware:**
   Desconecte el cable USB-C directamente desde el puerto de la computadora para cortar de forma simultánea los rieles de 5 V (`VIN`) y 3.3 V antes de tocar componentes, desconectar cables o guardar las protoboards.
3. **Detener el servidor Node-RED:**
   Cierre la pestaña del navegador, regrese a la terminal donde se ejecuta Node-RED y presione `Ctrl + C` (si Windows pregunta *¿Desea terminar el trabajo por lotes (S/N)?*, ingrese `S` y presione `Enter`) para cerrar el proceso sin dejar archivos bloqueados.
4. **Desactivar la zona inalámbrica móvil:**
   Regrese a **Configuración -> Red e Internet -> Zona con cobertura inalámbrica móvil** en Windows y cambie el interruptor superior a **Desactivado**.
