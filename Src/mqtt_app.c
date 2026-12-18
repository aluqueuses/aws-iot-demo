/*
 * FreeRTOS V202107.00
 * Copyright (C) 2021 Amazon.com, Inc. or its affiliates.  All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
 * the Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
 * FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * http://www.FreeRTOS.org
 * http://aws.amazon.com/freertos
 *
 */

/*
 * MQTT application: publishes the board temperature to AWS IoT Core over a
 * mutually authenticated TLS connection, from a single task (vMqttAppTask).
 *
 * The Example shown below uses MQTT APIs to create MQTT messages and send them
 * over the mutually authenticated network connection established with the
 * MQTT broker. This example is single threaded and uses statically allocated
 * memory. It publishes the board temperature with QoS0 to a topic it is also
 * subscribed to.
 *
 * A mutually authenticated TLS connection is used to connect to the
 * MQTT message broker in this example. Define democonfigMQTT_BROKER_ENDPOINT
 * and democonfigROOT_CA_PEM, in mqtt_demo_mutual_auth_config.h, and the client
 * private key and certificate, in aws_clientcredential_keys.h, to establish a
 * mutually authenticated connection.
 */

/**
 * @file mqtt_app.c
 * @brief Single-task MQTT application for AWS IoT Core.
 */

/* Standard includes. */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* Demo Specific configs. */
#include "mqtt_demo_mutual_auth_config.h"

/* Application interface. */
#include "mqtt_app.h"

/* Wi-Fi driver. */
#include "iot_wifi.h"

/* Kernel includes. */
#include "FreeRTOS.h"
#include "task.h"

/* MQTT library includes. */
#include "core_mqtt.h"

/* Retry utilities include. */
#include "backoff_algorithm.h"

/* Include PKCS11 helpers header. */
#include "pkcs11_helpers.h"

/* Transport interface implementation include header for TLS. */
#include "transport_secure_sockets.h"

/* Include header for connection configurations. */
#include "aws_clientcredential.h"

/* Include header for client credentials. */
#include "aws_clientcredential_keys.h"

/* Include header for root CA certificates. */
#include "iot_default_root_certificates.h"

/* AWS IoT metrics string sent as MQTT username. */
#include "aws_iot_metrics.h"

/* Board support: LEDs and temperature sensor. */
#include "main.h"
#include "stm32l475e_iot01_tsensor.h"

/*------------------------- Configuration ---------------------------*/

/* These macros are only used inside vMqttAppTask(): every helper function
 * below receives the values it needs as parameters. */

/** @brief MQTT broker (AWS IoT Core endpoint) and port. */
#ifndef democonfigMQTT_BROKER_ENDPOINT
    #define democonfigMQTT_BROKER_ENDPOINT    clientcredentialMQTT_BROKER_ENDPOINT
#endif
#ifndef democonfigMQTT_BROKER_PORT
    #define democonfigMQTT_BROKER_PORT        clientcredentialMQTT_BROKER_PORT
#endif

/** @brief Root CA certificate of the broker. */
#ifndef democonfigROOT_CA_PEM
    #define democonfigROOT_CA_PEM    tlsATS1_ROOT_CERTIFICATE_PEM
#endif

/** @brief MQTT client identifier; must be unique for each device. */
#ifndef democonfigCLIENT_IDENTIFIER
    #define democonfigCLIENT_IDENTIFIER    clientcredentialIOT_THING_NAME
#endif

/** @brief Topic the temperature is published to. The application also
 * subscribes to it to receive the echo of each message. */
#define mqttexampleTOPIC                             democonfigCLIENT_IDENTIFIER "/example/topic"

/** @brief Topic for messages sent to the board (commands). */
#define mqttexampleCOMMAND_TOPIC                     democonfigCLIENT_IDENTIFIER "/cmd"

/** @brief Maximum number of subscribed topics. */
#define mqttMAX_SUBSCRIPTIONS                        ( 4U )

/** @brief Backoff parameters for retrying the TLS connection and the subscription. */
#define mqttexampleRETRY_MAX_ATTEMPTS                ( 5U )
#define mqttexampleRETRY_BACKOFF_BASE_MS             ( 500U )
#define mqttexampleRETRY_MAX_BACKOFF_DELAY_MS        ( 5000U )

/** @brief Wi-Fi connection attempts and initial delay between them (doubled after each failure). */
#define mqttexampleWIFI_CONNECT_ATTEMPTS             ( 5U )
#define mqttexampleWIFI_RETRY_DELAY_MS               ( 1000U )

/** @brief Send and receive timeout of the TLS socket. */
#define mqttexampleTRANSPORT_SEND_RECV_TIMEOUT_MS    ( 500U )

/** @brief Timeout for receiving CONNACK after sending CONNECT. */
#define mqttexampleCONNACK_RECV_TIMEOUT_MS           ( 1000U )

/** @brief Keep alive interval reported to the broker. */
#define mqttexampleKEEP_ALIVE_TIMEOUT_SECONDS        ( 60U )

/** @brief Maximum time to wait for an expected packet (SUBACK or the echo of a PUBLISH). */
#define mqttexampleWAIT_FOR_PACKET_TIMEOUT_MS        ( 20000U )

/** @brief Time between publishes, and before starting over after a failure. */
#define mqttexampleDELAY_BETWEEN_PUBLISHES_TICKS     ( pdMS_TO_TICKS( 20000U ) )
#define mqttexampleDELAY_BEFORE_RECONNECT_TICKS      ( pdMS_TO_TICKS( 5000U ) )

/** @brief Each MQTT_ProcessLoop() call inside prvWaitForPacket() lasts this long. */
#define mqttPROCESS_LOOP_SLICE_MS                    ( 500U )

#define MILLISECONDS_PER_SECOND                      ( 1000U )
#define MILLISECONDS_PER_TICK                        ( MILLISECONDS_PER_SECOND / configTICK_RATE_HZ )

/*-----------------------------------------------------------*/

/**
 * @brief Each compilation unit that consumes the NetworkContext must define it.
 * It should contain a single pointer to the type of your desired transport.
 */
struct NetworkContext
{
    SecureSocketsTransportParams_t * pParams;
};

/**
 * @brief Function called when a PUBLISH arrives on a subscribed topic.
 *
 * It runs inside MQTT_ProcessLoop(), in the application task: keep it short
 * and do not call MQTT functions from it. The buffers are only valid during
 * the call and are not '\0'-terminated.
 */
typedef void ( * MqttMessageHandler_t )( const char * pcTopic,
                                         uint16_t usTopicLength,
                                         const char * pcPayload,
                                         size_t xPayloadLength );

/** @brief A subscribed topic filter and the function that handles its messages. */
typedef struct
{
    const char * pcTopicFilter;
    MqttMessageHandler_t pxHandler;
} MqttSubscription_t;

/*----------------------- Message handlers --------------------------*/

/* Add a handler here for each new topic and list it in xSubscriptions
 * inside vMqttAppTask(). */

/**
 * @brief Echo of the temperature published by this board. Nothing to do:
 * prvWaitForPacket() already uses it to check that the connection works.
 */
static void prvHandleTemperatureMessage( const char * pcTopic,
                                         uint16_t usTopicLength,
                                         const char * pcPayload,
                                         size_t xPayloadLength );

/**
 * @brief Message sent to the board on mqttexampleCOMMAND_TOPIC.
 */
static void prvHandleCommandMessage( const char * pcTopic,
                                     uint16_t usTopicLength,
                                     const char * pcPayload,
                                     size_t xPayloadLength );

/*-------------------------- Helpers --------------------------------*/

/**
 * @brief Connects to a Wi-Fi access point, retrying with a doubling delay.
 * Returns immediately if the board is already connected.
 *
 * @return pdPASS if connected; pdFAIL otherwise.
 */
static BaseType_t prvConnectToWiFi( const char * pcSSID,
                                    const char * pcPassword,
                                    WIFISecurity_t xSecurity,
                                    uint32_t ulMaxAttempts,
                                    uint32_t ulRetryDelayMs );

/**
 * @brief Waits for the next backoff delay of pxRetryParams.
 *
 * @return pdPASS if another attempt may be made; pdFAIL if retries are exhausted.
 */
static BaseType_t prvBackoffForRetry( BackoffAlgorithmContext_t * pxRetryParams );

/**
 * @brief Opens a mutually authenticated TLS connection with the broker,
 * retrying according to pxRetryParams.
 *
 * @return pdPASS on success; pdFAIL otherwise.
 */
static BaseType_t prvConnectToServerWithBackoffRetries( NetworkContext_t * pxNetworkContext,
                                                        const char * pcHostName,
                                                        uint16_t usPort,
                                                        const char * pcRootCaPem,
                                                        uint32_t ulSendRecvTimeoutMs,
                                                        BackoffAlgorithmContext_t * pxRetryParams );

/**
 * @brief Initializes the MQTT context over the TLS connection, sends CONNECT
 * (clean session) and waits for CONNACK.
 *
 * @return pdPASS on success; pdFAIL otherwise.
 */
static BaseType_t prvCreateMQTTConnectionWithBroker( MQTTContext_t * pxMQTTContext,
                                                     NetworkContext_t * pxNetworkContext,
                                                     const MQTTFixedBuffer_t * pxNetworkBuffer,
                                                     const char * pcClientIdentifier,
                                                     uint16_t usKeepAliveSeconds,
                                                     uint32_t ulConnackTimeoutMs );

/**
 * @brief Subscribes to pcTopicFilter and waits for SUBACK, retrying according
 * to pxRetryParams if the broker rejects the subscription. Once accepted,
 * messages matching the filter are passed to pxHandler.
 *
 * @return pdPASS if the subscription was accepted; pdFAIL otherwise.
 */
static BaseType_t prvMQTTSubscribeWithBackoffRetries( MQTTContext_t * pxMQTTContext,
                                                      const char * pcTopicFilter,
                                                      MqttMessageHandler_t pxHandler,
                                                      BackoffAlgorithmContext_t * pxRetryParams,
                                                      uint32_t ulAckTimeoutMs );

/**
 * @brief Publishes pcPayload on pcTopic with QoS0.
 *
 * @return pdPASS if the PUBLISH was sent; pdFAIL otherwise.
 */
static BaseType_t prvMQTTPublishToTopic( MQTTContext_t * pxMQTTContext,
                                         const char * pcTopic,
                                         const char * pcPayload );

/**
 * @brief Reads the HTS221 sensor and writes {"temp":"23.5"} into pcBuffer,
 * rounded to tenths of a degree.
 */
static void prvBuildTemperaturePayload( char * pcBuffer,
                                        size_t xBufferSize );

/**
 * @brief Runs MQTT_ProcessLoop() until a packet of type usPacketType arrives
 * or ulTimeoutMs elapses. For MQTT_PACKET_TYPE_PUBLISH, pcTopic (if not NULL)
 * is the topic the PUBLISH must arrive on; other topics keep waiting.
 *
 * @return pdPASS if the packet arrived; pdFAIL otherwise.
 */
static BaseType_t prvWaitForPacket( MQTTContext_t * pxMQTTContext,
                                    uint16_t usPacketType,
                                    const char * pcTopic,
                                    uint32_t ulTimeoutMs );

/* Time source and callbacks required by the MQTT library. */
static uint32_t prvGetTimeMs( void );
static void prvEventCallback( MQTTContext_t * pxMQTTContext,
                              MQTTPacketInfo_t * pxPacketInfo,
                              MQTTDeserializedInfo_t * pxDeserializedInfo );
static void prvMQTTProcessResponse( MQTTPacketInfo_t * pxIncomingPacket,
                                    uint16_t usPacketId );
static void prvMQTTProcessIncomingPublish( MQTTPublishInfo_t * pxPublishInfo );

/*------------------- State shared with the MQTT callback ------------------*/

/* The MQTT library reports incoming packets through prvEventCallback(), which
 * cannot receive extra arguments, so this state lives at file scope. */

/** @brief Reference time for prvGetTimeMs(). */
static uint32_t ulGlobalEntryTimeMs;

/** @brief Packet identifiers of the last PUBLISH and SUBSCRIBE sent. */
static uint16_t usPublishPacketIdentifier;
static uint16_t usSubscribePacketIdentifier;

/** @brief Packet prvWaitForPacket() is waiting for, set by the callback when it arrives. */
static uint16_t usAwaitedPacketType = 0U;
static BaseType_t xAwaitedPacketReceived = pdFALSE;

/** @brief Topic prvWaitForPacket() is waiting a PUBLISH on (NULL: any topic). */
static const char * pcAwaitedTopic = NULL;

/** @brief Status the broker returned in the last SUBACK. */
static MQTTSubAckStatus_t xSubAckStatus = MQTTSubAckFailure;

/** @brief Accepted subscriptions, used to dispatch incoming messages. */
static MqttSubscription_t xSubscriptions[ mqttMAX_SUBSCRIPTIONS ];
static uint32_t ulSubscriptionCount = 0U;

/*-----------------------------------------------------------*/

void vMqttAppTask( void * pvParameters )
{
    /* Topics the application subscribes to and the function that handles the
     * messages received on each one. To add a topic, add a line here (and
     * raise mqttMAX_SUBSCRIPTIONS if needed). The AWS IoT policy of the
     * device must allow subscribing to and receiving from every topic. */
    static const MqttSubscription_t xAppSubscriptions[] =
    {
        { mqttexampleTOPIC,         prvHandleTemperatureMessage },
        { mqttexampleCOMMAND_TOPIC, prvHandleCommandMessage     },
    };
    static uint8_t ucNetworkBuffer[ democonfigNETWORK_BUFFER_SIZE ];
    const MQTTFixedBuffer_t xNetworkBuffer = { ucNetworkBuffer, sizeof( ucNetworkBuffer ) };
    NetworkContext_t xNetworkContext = { 0 };
    MQTTContext_t xMQTTContext = { 0 };
    SecureSocketsTransportParams_t secureSocketsTransportParams = { 0 };
    BackoffAlgorithmContext_t xRetryParams;
    char cPayload[ 32 ];
    uint32_t ulIndex;
    BaseType_t xStatus;
    BaseType_t xIsTlsConnected;
    BaseType_t xIsMqttConnected;

    ( void ) pvParameters;

    /* Reference time for prvGetTimeMs(), used by the MQTT library. */
    ulGlobalEntryTimeMs = prvGetTimeMs();
    xNetworkContext.pParams = &secureSocketsTransportParams;

    for( ; ; )
    {
        xIsTlsConnected = pdFALSE;
        xIsMqttConnected = pdFALSE;

        /****************************** Connect. ******************************/

        xStatus = prvConnectToWiFi( clientcredentialWIFI_SSID,
                                    clientcredentialWIFI_PASSWORD,
                                    clientcredentialWIFI_SECURITY,
                                    mqttexampleWIFI_CONNECT_ATTEMPTS,
                                    mqttexampleWIFI_RETRY_DELAY_MS );

        if( xStatus == pdPASS )
        {
            BackoffAlgorithm_InitializeParams( &xRetryParams,
                                               mqttexampleRETRY_BACKOFF_BASE_MS,
                                               mqttexampleRETRY_MAX_BACKOFF_DELAY_MS,
                                               mqttexampleRETRY_MAX_ATTEMPTS );
            xStatus = prvConnectToServerWithBackoffRetries( &xNetworkContext,
                                                            democonfigMQTT_BROKER_ENDPOINT,
                                                            democonfigMQTT_BROKER_PORT,
                                                            democonfigROOT_CA_PEM,
                                                            mqttexampleTRANSPORT_SEND_RECV_TIMEOUT_MS,
                                                            &xRetryParams );
            xIsTlsConnected = xStatus;
        }

        if( xStatus == pdPASS )
        {
            xStatus = prvCreateMQTTConnectionWithBroker( &xMQTTContext,
                                                         &xNetworkContext,
                                                         &xNetworkBuffer,
                                                         democonfigCLIENT_IDENTIFIER,
                                                         mqttexampleKEEP_ALIVE_TIMEOUT_SECONDS,
                                                         mqttexampleCONNACK_RECV_TIMEOUT_MS );
            xIsMqttConnected = xStatus;
        }

        /**************************** Subscribe. ******************************/

        /* A new connection starts with a clean session and no subscriptions. */
        ulSubscriptionCount = 0U;

        for( ulIndex = 0U;
             ( xStatus == pdPASS ) && ( ulIndex < ( sizeof( xAppSubscriptions ) / sizeof( xAppSubscriptions[ 0 ] ) ) );
             ulIndex++ )
        {
            BackoffAlgorithm_InitializeParams( &xRetryParams,
                                               mqttexampleRETRY_BACKOFF_BASE_MS,
                                               mqttexampleRETRY_MAX_BACKOFF_DELAY_MS,
                                               mqttexampleRETRY_MAX_ATTEMPTS );
            xStatus = prvMQTTSubscribeWithBackoffRetries( &xMQTTContext,
                                                          xAppSubscriptions[ ulIndex ].pcTopicFilter,
                                                          xAppSubscriptions[ ulIndex ].pxHandler,
                                                          &xRetryParams,
                                                          mqttexampleWAIT_FOR_PACKET_TIMEOUT_MS );
        }

        /***************************** Publish loop. ****************************/

        /* Publish while everything works. The application is subscribed to the
         * same topic, so the broker sends each message back; not receiving that
         * echo means the connection is no longer usable. */
        while( xStatus == pdPASS )
        {
            prvBuildTemperaturePayload( cPayload, sizeof( cPayload ) );
            xStatus = prvMQTTPublishToTopic( &xMQTTContext, mqttexampleTOPIC, cPayload );

            if( xStatus == pdPASS )
            {
                /* Wait for the echo on the temperature topic; messages on other
                 * topics are handled meanwhile but do not count as the echo. */
                xStatus = prvWaitForPacket( &xMQTTContext,
                                            MQTT_PACKET_TYPE_PUBLISH,
                                            mqttexampleTOPIC,
                                            mqttexampleWAIT_FOR_PACKET_TIMEOUT_MS );
            }

            if( xStatus == pdPASS )
            {
                /* Toggle the LEDs to signal a successful publish. */
                HAL_GPIO_TogglePin( GPIOA, GPIO_PIN_5 );
                BSP_LED_Toggle( LED_GREEN );
                vTaskDelay( mqttexampleDELAY_BETWEEN_PUBLISHES_TICKS );
            }
        }

        /*************************** Disconnect. ***************************/

        LogWarn( ( "Connection with %s lost. Reconnecting...", democonfigMQTT_BROKER_ENDPOINT ) );

        if( xIsMqttConnected == pdTRUE )
        {
            ( void ) MQTT_Disconnect( &xMQTTContext );
        }

        if( xIsTlsConnected == pdTRUE )
        {
            ( void ) SecureSocketsTransport_Disconnect( &xNetworkContext );
        }

        vTaskDelay( mqttexampleDELAY_BEFORE_RECONNECT_TICKS );
    }
}
/*-----------------------------------------------------------*/

static void prvHandleTemperatureMessage( const char * pcTopic,
                                         uint16_t usTopicLength,
                                         const char * pcPayload,
                                         size_t xPayloadLength )
{
    LogInfo( ( "Echo received on %.*s: %.*s",
               usTopicLength, pcTopic, ( int ) xPayloadLength, pcPayload ) );
}
/*-----------------------------------------------------------*/

static void prvHandleCommandMessage( const char * pcTopic,
                                     uint16_t usTopicLength,
                                     const char * pcPayload,
                                     size_t xPayloadLength )
{
    LogInfo( ( "Command received on %.*s: %.*s",
               usTopicLength, pcTopic, ( int ) xPayloadLength, pcPayload ) );

    /* TODO: act on the command. For example, to switch the green LED with
     * the messages "on" and "off":
     *
     * if( ( xPayloadLength == 2U ) && ( strncmp( pcPayload, "on", 2U ) == 0 ) )
     * {
     *     BSP_LED_On( LED_GREEN );
     * }
     * else if( ( xPayloadLength == 3U ) && ( strncmp( pcPayload, "off", 3U ) == 0 ) )
     * {
     *     BSP_LED_Off( LED_GREEN );
     * }
     */
}
/*-----------------------------------------------------------*/

static BaseType_t prvConnectToWiFi( const char * pcSSID,
                                    const char * pcPassword,
                                    WIFISecurity_t xSecurity,
                                    uint32_t ulMaxAttempts,
                                    uint32_t ulRetryDelayMs )
{
    WIFINetworkParams_t xNetworkParams = { 0 };
    uint32_t ulAttempt;

    if( WIFI_IsConnected( NULL ) == pdTRUE )
    {
        return pdPASS;
    }

    xNetworkParams.ucSSIDLength = ( uint8_t ) strlen( pcSSID );
    memcpy( xNetworkParams.ucSSID, pcSSID, xNetworkParams.ucSSIDLength );
    xNetworkParams.xSecurity = xSecurity;

    if( xSecurity != eWiFiSecurityOpen )
    {
        xNetworkParams.xPassword.xWPA.ucLength = ( uint8_t ) strlen( pcPassword );
        memcpy( xNetworkParams.xPassword.xWPA.cPassphrase, pcPassword,
                xNetworkParams.xPassword.xWPA.ucLength );
    }

    for( ulAttempt = 1; ulAttempt <= ulMaxAttempts; ulAttempt++ )
    {
        LogInfo( ( "Connecting to Wi-Fi network %s (attempt %lu).", pcSSID, ulAttempt ) );

        if( WIFI_ConnectAP( &xNetworkParams ) == eWiFiSuccess )
        {
            LogInfo( ( "Connected to Wi-Fi network %s.", pcSSID ) );
            return pdPASS;
        }

        vTaskDelay( pdMS_TO_TICKS( ulRetryDelayMs ) );
        ulRetryDelayMs *= 2U;
    }

    LogError( ( "Could not connect to Wi-Fi network %s.", pcSSID ) );
    return pdFAIL;
}
/*-----------------------------------------------------------*/

static BaseType_t prvBackoffForRetry( BackoffAlgorithmContext_t * pxRetryParams )
{
    BaseType_t xReturnStatus = pdFAIL;
    uint16_t usNextRetryBackOff = 0U;
    BackoffAlgorithmStatus_t xBackoffAlgStatus;
    uint32_t ulRandomNum = 0;

    /* The PKCS#11 module provides the random number used as jitter. */
    if( xPkcs11GenerateRandomNumber( ( uint8_t * ) &ulRandomNum,
                                     sizeof( ulRandomNum ) ) == pdPASS )
    {
        xBackoffAlgStatus = BackoffAlgorithm_GetNextBackoff( pxRetryParams, ulRandomNum, &usNextRetryBackOff );

        if( xBackoffAlgStatus == BackoffAlgorithmRetriesExhausted )
        {
            LogError( ( "All retry attempts have exhausted. Operation will not be retried" ) );
        }
        else if( xBackoffAlgStatus == BackoffAlgorithmSuccess )
        {
            vTaskDelay( pdMS_TO_TICKS( usNextRetryBackOff ) );
            xReturnStatus = pdPASS;

            LogInfo( ( "Retry attempt %lu out of maximum retry attempts %lu.",
                       ( pxRetryParams->attemptsDone + 1 ),
                       pxRetryParams->maxRetryAttempts ) );
        }
    }
    else
    {
        LogError( ( "Unable to retry operation with broker: Random number generation failed" ) );
    }

    return xReturnStatus;
}
/*-----------------------------------------------------------*/

static BaseType_t prvConnectToServerWithBackoffRetries( NetworkContext_t * pxNetworkContext,
                                                        const char * pcHostName,
                                                        uint16_t usPort,
                                                        const char * pcRootCaPem,
                                                        uint32_t ulSendRecvTimeoutMs,
                                                        BackoffAlgorithmContext_t * pxRetryParams )
{
    ServerInfo_t xServerInfo = { 0 };
    SocketsConfig_t xSocketsConfig = { 0 };
    TransportSocketStatus_t xNetworkStatus;
    BaseType_t xBackoffStatus = pdFAIL;

    xServerInfo.pHostName = pcHostName;
    xServerInfo.hostNameLength = strlen( pcHostName );
    xServerInfo.port = usPort;

    /* TLS with server and client authentication. */
    xSocketsConfig.enableTls = true;
    xSocketsConfig.pAlpnProtos = NULL;
    xSocketsConfig.maxFragmentLength = 0;
    xSocketsConfig.disableSni = false;
    xSocketsConfig.pRootCa = pcRootCaPem;
    xSocketsConfig.rootCaSize = strlen( pcRootCaPem ) + 1U; /* Size includes the terminating '\0'. */
    xSocketsConfig.sendTimeoutMs = ulSendRecvTimeoutMs;
    xSocketsConfig.recvTimeoutMs = ulSendRecvTimeoutMs;

    do
    {
        LogInfo( ( "Creating a TLS connection to %s:%u.", pcHostName, usPort ) );
        xNetworkStatus = SecureSocketsTransport_Connect( pxNetworkContext,
                                                         &xServerInfo,
                                                         &xSocketsConfig );

        if( xNetworkStatus != TRANSPORT_SOCKET_STATUS_SUCCESS )
        {
            LogWarn( ( "Connection to the broker failed. Attempting connection retry after backoff delay." ) );
            xBackoffStatus = prvBackoffForRetry( pxRetryParams );
        }
    } while( ( xNetworkStatus != TRANSPORT_SOCKET_STATUS_SUCCESS ) && ( xBackoffStatus == pdPASS ) );

    return ( xNetworkStatus == TRANSPORT_SOCKET_STATUS_SUCCESS ) ? pdPASS : pdFAIL;
}
/*-----------------------------------------------------------*/

static BaseType_t prvCreateMQTTConnectionWithBroker( MQTTContext_t * pxMQTTContext,
                                                     NetworkContext_t * pxNetworkContext,
                                                     const MQTTFixedBuffer_t * pxNetworkBuffer,
                                                     const char * pcClientIdentifier,
                                                     uint16_t usKeepAliveSeconds,
                                                     uint32_t ulConnackTimeoutMs )
{
    MQTTStatus_t xResult;
    MQTTConnectInfo_t xConnectInfo = { 0 };
    bool xSessionPresent;
    TransportInterface_t xTransport;

    xTransport.pNetworkContext = pxNetworkContext;
    xTransport.send = SecureSocketsTransport_Send;
    xTransport.recv = SecureSocketsTransport_Recv;

    xResult = MQTT_Init( pxMQTTContext, &xTransport, prvGetTimeMs, prvEventCallback, pxNetworkBuffer );
    configASSERT( xResult == MQTTSuccess );

    /* Clean session: the broker keeps no state for this client between connections. */
    xConnectInfo.cleanSession = true;
    xConnectInfo.pClientIdentifier = pcClientIdentifier;
    xConnectInfo.clientIdentifierLength = ( uint16_t ) strlen( pcClientIdentifier );

    /* The metrics string is sent as username to report OS and library versions to AWS IoT. */
    xConnectInfo.pUserName = AWS_IOT_METRICS_STRING;
    xConnectInfo.userNameLength = AWS_IOT_METRICS_STRING_LENGTH;

    /* If no other packet is sent within this period, the library sends PINGREQ. */
    xConnectInfo.keepAliveSeconds = usKeepAliveSeconds;

    /* No Last Will and Testament. */
    xResult = MQTT_Connect( pxMQTTContext, &xConnectInfo, NULL, ulConnackTimeoutMs, &xSessionPresent );

    if( xResult != MQTTSuccess )
    {
        LogError( ( "Failed to establish MQTT connection as %s: %s",
                    pcClientIdentifier, MQTT_Status_strerror( xResult ) ) );
        return pdFAIL;
    }

    LogInfo( ( "MQTT connection established as %s.", pcClientIdentifier ) );
    return pdPASS;
}
/*-----------------------------------------------------------*/

static BaseType_t prvMQTTSubscribeWithBackoffRetries( MQTTContext_t * pxMQTTContext,
                                                      const char * pcTopicFilter,
                                                      MqttMessageHandler_t pxHandler,
                                                      BackoffAlgorithmContext_t * pxRetryParams,
                                                      uint32_t ulAckTimeoutMs )
{
    MQTTStatus_t xResult;
    MQTTSubscribeInfo_t xSubscription = { 0 };

    if( ulSubscriptionCount >= mqttMAX_SUBSCRIPTIONS )
    {
        LogError( ( "Cannot subscribe to %s: raise mqttMAX_SUBSCRIPTIONS.", pcTopicFilter ) );
        return pdFAIL;
    }

    xSubscription.qos = MQTTQoS1;
    xSubscription.pTopicFilter = pcTopicFilter;
    xSubscription.topicFilterLength = ( uint16_t ) strlen( pcTopicFilter );

    do
    {
        xSubAckStatus = MQTTSubAckFailure;
        usSubscribePacketIdentifier = MQTT_GetPacketId( pxMQTTContext );

        LogInfo( ( "Attempt to subscribe to the MQTT topic %s.", pcTopicFilter ) );
        xResult = MQTT_Subscribe( pxMQTTContext, &xSubscription, 1U, usSubscribePacketIdentifier );

        if( xResult != MQTTSuccess )
        {
            LogError( ( "Failed to SUBSCRIBE to MQTT topic %s. Error=%s",
                        pcTopicFilter, MQTT_Status_strerror( xResult ) ) );
            return pdFAIL;
        }

        /* The callback stores the broker's answer in xSubAckStatus. */
        if( prvWaitForPacket( pxMQTTContext, MQTT_PACKET_TYPE_SUBACK, NULL, ulAckTimeoutMs ) != pdPASS )
        {
            return pdFAIL;
        }

        if( xSubAckStatus != MQTTSubAckFailure )
        {
            LogInfo( ( "Subscribed to the topic %s with maximum QoS %u.", pcTopicFilter, xSubAckStatus ) );

            /* From now on, messages matching the filter go to pxHandler. */
            xSubscriptions[ ulSubscriptionCount ].pcTopicFilter = pcTopicFilter;
            xSubscriptions[ ulSubscriptionCount ].pxHandler = pxHandler;
            ulSubscriptionCount++;
            return pdPASS;
        }

        LogWarn( ( "Server rejected subscription request. Attempting to re-subscribe to topic %s.", pcTopicFilter ) );
    } while( prvBackoffForRetry( pxRetryParams ) == pdPASS );

    return pdFAIL;
}
/*-----------------------------------------------------------*/

static BaseType_t prvMQTTPublishToTopic( MQTTContext_t * pxMQTTContext,
                                         const char * pcTopic,
                                         const char * pcPayload )
{
    MQTTStatus_t xResult;
    MQTTPublishInfo_t xMQTTPublishInfo = { 0 };

    xMQTTPublishInfo.qos = MQTTQoS0;
    xMQTTPublishInfo.retain = false;
    xMQTTPublishInfo.pTopicName = pcTopic;
    xMQTTPublishInfo.topicNameLength = ( uint16_t ) strlen( pcTopic );
    xMQTTPublishInfo.pPayload = pcPayload;
    xMQTTPublishInfo.payloadLength = strlen( pcPayload );

    LogInfo( ( "Publish %s to the MQTT topic %s.", pcPayload, pcTopic ) );

    /* The packet ID is not used for a QoS0 publish. */
    usPublishPacketIdentifier = MQTT_GetPacketId( pxMQTTContext );
    xResult = MQTT_Publish( pxMQTTContext, &xMQTTPublishInfo, usPublishPacketIdentifier );

    if( xResult != MQTTSuccess )
    {
        LogError( ( "Failed to send PUBLISH message to broker: Topic=%s, Error=%s",
                    pcTopic, MQTT_Status_strerror( xResult ) ) );
        return pdFAIL;
    }

    return pdPASS;
}
/*-----------------------------------------------------------*/

static void prvBuildTemperaturePayload( char * pcBuffer,
                                        size_t xBufferSize )
{
    float fTemp = BSP_TSENSOR_ReadTemp();
    int32_t lTenths = ( int32_t ) ( fTemp * 10.0f + ( ( fTemp >= 0.0f ) ? 0.5f : -0.5f ) );

    /* Integer formatting also handles negative values. */
    ( void ) snprintf( pcBuffer, xBufferSize, "{\"temp\":\"%s%ld.%ld\"}",
                       ( lTenths < 0 ) ? "-" : "",
                       ( long ) ( labs( lTenths ) / 10 ),
                       ( long ) ( labs( lTenths ) % 10 ) );
}
/*-----------------------------------------------------------*/

static BaseType_t prvWaitForPacket( MQTTContext_t * pxMQTTContext,
                                    uint16_t usPacketType,
                                    const char * pcTopic,
                                    uint32_t ulTimeoutMs )
{
    MQTTStatus_t xMQTTStatus = MQTTSuccess;
    uint32_t ulStartMs = prvGetTimeMs();

    /* The event callback sets xAwaitedPacketReceived when a packet of this
     * type arrives (for a PUBLISH, only if it arrives on pcAwaitedTopic). */
    usAwaitedPacketType = usPacketType;
    pcAwaitedTopic = pcTopic;
    xAwaitedPacketReceived = pdFALSE;

    while( ( xAwaitedPacketReceived == pdFALSE ) &&
           ( xMQTTStatus == MQTTSuccess ) &&
           ( ( prvGetTimeMs() - ulStartMs ) < ulTimeoutMs ) )
    {
        xMQTTStatus = MQTT_ProcessLoop( pxMQTTContext, mqttPROCESS_LOOP_SLICE_MS );
    }

    usAwaitedPacketType = 0U;
    pcAwaitedTopic = NULL;

    if( xAwaitedPacketReceived == pdFALSE )
    {
        LogError( ( "Did not receive packet type %02X%s%s within %lu ms. Status=%s",
                    usPacketType,
                    ( pcTopic != NULL ) ? " on " : "",
                    ( pcTopic != NULL ) ? pcTopic : "",
                    ulTimeoutMs, MQTT_Status_strerror( xMQTTStatus ) ) );
        return pdFAIL;
    }

    return pdPASS;
}
/*-----------------------------------------------------------*/

static void prvMQTTProcessResponse( MQTTPacketInfo_t * pxIncomingPacket,
                                    uint16_t usPacketId )
{
    uint8_t * pucPayload = NULL;
    size_t xSize = 0;

    switch( pxIncomingPacket->type )
    {
        case MQTT_PACKET_TYPE_PUBACK:
            LogInfo( ( "PUBACK received for packet Id %u.", usPacketId ) );
            configASSERT( usPublishPacketIdentifier == usPacketId );
            break;

        case MQTT_PACKET_TYPE_SUBACK:
            if( usAwaitedPacketType == MQTT_PACKET_TYPE_SUBACK )
            {
                xAwaitedPacketReceived = pdTRUE;
            }

            /* One status code per topic filter; this application subscribes to one. */
            if( ( MQTT_GetSubAckStatusCodes( pxIncomingPacket, &pucPayload, &xSize ) == MQTTSuccess ) &&
                ( xSize > 0U ) )
            {
                xSubAckStatus = ( MQTTSubAckStatus_t ) pucPayload[ 0 ];
            }

            configASSERT( usSubscribePacketIdentifier == usPacketId );
            break;

        case MQTT_PACKET_TYPE_PINGRESP:
            LogInfo( ( "Ping Response successfully received." ) );
            break;

        default:
            LogWarn( ( "prvMQTTProcessResponse() called with unknown packet type:(%02X).",
                       pxIncomingPacket->type ) );
    }
}
/*-----------------------------------------------------------*/

static void prvMQTTProcessIncomingPublish( MQTTPublishInfo_t * pxPublishInfo )
{
    uint32_t ulIndex;
    bool xIsMatch = false;

    configASSERT( pxPublishInfo != NULL );

    /* Tell prvWaitForPacket() if this is the PUBLISH it is waiting for. */
    if( ( usAwaitedPacketType == MQTT_PACKET_TYPE_PUBLISH ) &&
        ( ( pcAwaitedTopic == NULL ) ||
          ( ( pxPublishInfo->topicNameLength == strlen( pcAwaitedTopic ) ) &&
            ( strncmp( pcAwaitedTopic, pxPublishInfo->pTopicName, pxPublishInfo->topicNameLength ) == 0 ) ) ) )
    {
        xAwaitedPacketReceived = pdTRUE;
    }

    /* Pass the message to the handler of the first subscription whose filter
     * matches the topic (MQTT wildcards + and # are supported). */
    for( ulIndex = 0U; ( ulIndex < ulSubscriptionCount ) && ( xIsMatch == false ); ulIndex++ )
    {
        ( void ) MQTT_MatchTopic( pxPublishInfo->pTopicName,
                                  pxPublishInfo->topicNameLength,
                                  xSubscriptions[ ulIndex ].pcTopicFilter,
                                  ( uint16_t ) strlen( xSubscriptions[ ulIndex ].pcTopicFilter ),
                                  &xIsMatch );

        if( xIsMatch == true )
        {
            xSubscriptions[ ulIndex ].pxHandler( pxPublishInfo->pTopicName,
                                                 pxPublishInfo->topicNameLength,
                                                 ( const char * ) pxPublishInfo->pPayload,
                                                 pxPublishInfo->payloadLength );
        }
    }

    if( xIsMatch == false )
    {
        LogWarn( ( "Incoming Publish on %.*s does not match any subscription.",
                   pxPublishInfo->topicNameLength,
                   pxPublishInfo->pTopicName ) );
    }
}
/*-----------------------------------------------------------*/

static void prvEventCallback( MQTTContext_t * pxMQTTContext,
                              MQTTPacketInfo_t * pxPacketInfo,
                              MQTTDeserializedInfo_t * pxDeserializedInfo )
{
    ( void ) pxMQTTContext;

    if( ( pxPacketInfo->type & 0xF0U ) == MQTT_PACKET_TYPE_PUBLISH )
    {
        prvMQTTProcessIncomingPublish( pxDeserializedInfo->pPublishInfo );
    }
    else
    {
        prvMQTTProcessResponse( pxPacketInfo, pxDeserializedInfo->packetIdentifier );
    }
}
/*-----------------------------------------------------------*/

static uint32_t prvGetTimeMs( void )
{
    /* Elapsed time since the application started, so the 32-bit value
     * overflows as late as possible. */
    uint32_t ulTimeMs = ( uint32_t ) xTaskGetTickCount() * MILLISECONDS_PER_TICK;

    return ulTimeMs - ulGlobalEntryTimeMs;
}
/*-----------------------------------------------------------*/
