/*
 * Aplicación MQTT: publica la temperatura de la placa en AWS IoT Core.
 */
#ifndef MQTT_APP_H
#define MQTT_APP_H

#include "FreeRTOS.h"

/* Pila (en palabras) y prioridad de la tarea de la aplicación. */
#define appMQTT_TASK_STACK_SIZE    ( configMINIMAL_STACK_SIZE * 8 )
#define appMQTT_TASK_PRIORITY      ( tskIDLE_PRIORITY )

/**
 * @brief Tarea única de la aplicación. Conecta la Wi-Fi, abre la conexión
 * TLS + MQTT con AWS IoT Core, se suscribe al topic y publica la temperatura
 * periódicamente. Si algo falla, desconecta y vuelve a empezar. No retorna.
 *
 * Se crea con xTaskCreate( vMqttAppTask, "MQTT", appMQTT_TASK_STACK_SIZE,
 * NULL, appMQTT_TASK_PRIORITY, NULL ).
 */
void vMqttAppTask( void * pvParameters );

#endif /* MQTT_APP_H */
