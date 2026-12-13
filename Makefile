# 
# Makefile - Sistema de Iluminación Adaptativa PI + Semáforo Pomodoro para Proyecto Final de Sistemas Embebidos 6CM5 - ESCOM IPN
#

PIO   ?= pio
ENV   ?= esp32dev
PORT  ?= COM12
BAUD  ?= 115200

.PHONY: all build upload monitor flash clean ui help

all: build

## compilacion del firmware del ESP32 con PlatformIO
build:
	$(PIO) run -e $(ENV)

## Upload del firmware al ESP32
upload:
	$(PIO) run -e $(ENV) -t upload --upload-port $(PORT)

## Apertura del Monitor Serie en tiempo real
monitor:
	$(PIO) device monitor -p $(PORT) -b $(BAUD)

flash: upload monitor

clean:
	$(PIO) run -e $(ENV) -t clean

## Inicio del servidor local de Node-RED (http://127.0.0.1:1880/ui)
ui:
	node-red

## Lista de comandos disponibles
help:
	@echo "Uso: make [objetivo] [PORT=COMx]"
	@echo "  make build    - Compila el firmware para $(ENV)"
	@echo "  make upload   - Carga el binario al ESP32 en $(PORT)"
	@echo "  make monitor  - Abre el Monitor Serie a $(BAUD) baudios"
	@echo "  make flash    - Ejecuta upload seguido de monitor"
	@echo "  make clean    - Limpia los artefactos de compilacion"
	@echo "  make ui       - Arranca Node-RED en localhost:1880"