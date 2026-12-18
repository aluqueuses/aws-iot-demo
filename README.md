# Temperatura a AWS IoT Core desde la placa B-L475E-IOT01A

Aplicación para la placa ST **B-L475E-IOT01A** (STM32L475, Discovery IoT Node) que
lee el sensor de temperatura HTS221 y cada 20 s publica `{"temp":"23.5"}` por MQTT
en AWS IoT Core, sobre Wi-Fi y TLS con autenticación mutua. El LED verde cambia de
estado con cada publicación correcta.

Parte de Amazon FreeRTOS 202107.00, reducido a los ficheros que realmente se
compilan para esta aplicación.

## Configuración

1. `Src/aws_clientcredential.h`: endpoint de AWS IoT, nombre del *Thing*
   (también es el *client id* MQTT) y red Wi-Fi.
2. `Src/aws_clientcredential_keys.h`: certificado y clave privada del
   dispositivo. Cópialo de `aws_clientcredential_keys.h.example`. Está en
   `.gitignore` y no debe subirse al repositorio.

Topics:

- `<Thing name>/example/topic`: la placa publica aquí la temperatura y se suscribe para recibir el eco.
- `<Thing name>/cmd`: mensajes hacia la placa. Se tratan en `prvHandleCommandMessage()` (`Src/mqtt_app.c`).

Para añadir un topic, se añade una línea a `xAppSubscriptions` en `vMqttAppTask()` con su función manejadora. La política de AWS IoT del dispositivo debe permitir suscribirse a esos topics y recibir de ellos.

## Compilar

- **STM32CubeIDE**: importa `projects/st/stm32l475_discovery/ac6/aws_demos` y
  compila la configuración *Debug*.
- **Línea de comandos**: `make` en la raíz (necesita `arm-none-eabi-gcc`). Genera
  `build/aws_demos.elf`, `.bin` y `.hex`.

## Ver los mensajes

`client-certs/mosquitto_sub` tiene el comando para suscribirse al topic desde un
PC con el certificado del dispositivo.

## Estructura

| Directorio | Contenido |
|---|---|
| `Src/` | Código de la aplicación: `main.c` (arranque del hardware y la Wi-Fi, aprovisionamiento de claves y creación de la tarea), `mqtt_app.c` (tarea única `vMqttAppTask`: Wi-Fi, TLS + MQTT, suscripción, publicación y reconexión), credenciales |
| `vendors/st/boards/stm32l475_discovery/aws_demos/config_files/` | Configuración de FreeRTOS, coreMQTT, PKCS#11, Wi-Fi y de la app |
| `libraries/` | coreMQTT, backoff, Secure Sockets, PKCS#11, mbedTLS (solo criptografía) y utilidades |
| `freertos_kernel/` | Kernel de FreeRTOS (port ARM_CM4F, heap_5) |
| `vendors/st/` | HAL STM32L4, CMSIS, BSP de la placa, driver Wi-Fi Inventek y ports de FreeRTOS |

El TLS lo hace el módulo Wi-Fi (`USE_OFFLOAD_SSL`), por eso de mbedTLS solo
quedan las partes que usa PKCS#11.
