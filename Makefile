# Compilación por línea de comandos, equivalente a la configuración Debug del
# proyecto de STM32CubeIDE (projects/st/stm32l475_discovery/ac6/aws_demos).
#
#   make            -> build/aws_demos.elf, .bin y .hex
#   make clean
#
# Requiere arm-none-eabi-gcc y el fichero demos/include/aws_clientcredential_keys.h
# (ver demos/include/aws_clientcredential_keys.h.example).

PREFIX  ?= arm-none-eabi-
CC      := $(PREFIX)gcc
OBJCOPY := $(PREFIX)objcopy
SIZE    := $(PREFIX)size
BUILD   ?= build

BOARD := vendors/st/boards/stm32l475_discovery
LDSCRIPT := $(BOARD)/aws_demos/STM32L475VGTx_FLASH.ld
KEYS := demos/include/aws_clientcredential_keys.h

SRCS := \
    demos/common/pkcs11_helpers/pkcs11_helpers.c \
    demos/coreMQTT/mqtt_demo_mutual_auth.c \
    demos/demo_runner/aws_demo.c \
    demos/demo_runner/iot_demo_freertos.c \
    demos/demo_runner/iot_demo_runner.c \
    demos/dev_mode_key_provisioning/src/aws_dev_mode_key_provisioning.c \
    demos/network_manager/aws_iot_network_manager.c \
    freertos_kernel/event_groups.c \
    freertos_kernel/list.c \
    freertos_kernel/portable/GCC/ARM_CM4F/port.c \
    freertos_kernel/portable/MemMang/heap_5.c \
    freertos_kernel/queue.c \
    freertos_kernel/stream_buffer.c \
    freertos_kernel/tasks.c \
    freertos_kernel/timers.c \
    libraries/3rdparty/mbedtls/library/aes.c \
    libraries/3rdparty/mbedtls/library/asn1parse.c \
    libraries/3rdparty/mbedtls/library/asn1write.c \
    libraries/3rdparty/mbedtls/library/base64.c \
    libraries/3rdparty/mbedtls/library/bignum.c \
    libraries/3rdparty/mbedtls/library/ctr_drbg.c \
    libraries/3rdparty/mbedtls/library/ecdsa.c \
    libraries/3rdparty/mbedtls/library/ecp.c \
    libraries/3rdparty/mbedtls/library/ecp_curves.c \
    libraries/3rdparty/mbedtls/library/entropy.c \
    libraries/3rdparty/mbedtls/library/md.c \
    libraries/3rdparty/mbedtls/library/md_wrap.c \
    libraries/3rdparty/mbedtls/library/oid.c \
    libraries/3rdparty/mbedtls/library/pem.c \
    libraries/3rdparty/mbedtls/library/pk.c \
    libraries/3rdparty/mbedtls/library/pk_wrap.c \
    libraries/3rdparty/mbedtls/library/pkparse.c \
    libraries/3rdparty/mbedtls/library/pkwrite.c \
    libraries/3rdparty/mbedtls/library/platform_util.c \
    libraries/3rdparty/mbedtls/library/rsa.c \
    libraries/3rdparty/mbedtls/library/rsa_internal.c \
    libraries/3rdparty/mbedtls/library/sha1.c \
    libraries/3rdparty/mbedtls/library/sha256.c \
    libraries/3rdparty/mbedtls/library/threading.c \
    libraries/3rdparty/mbedtls/library/x509.c \
    libraries/3rdparty/mbedtls/library/x509_crt.c \
    libraries/3rdparty/mbedtls_utils/mbedtls_error.c \
    libraries/3rdparty/mbedtls_utils/mbedtls_utils.c \
    libraries/abstractions/backoff_algorithm/source/backoff_algorithm.c \
    libraries/abstractions/pkcs11/corePKCS11/source/core_pkcs11.c \
    libraries/abstractions/pkcs11/corePKCS11/source/core_pki_utils.c \
    libraries/abstractions/pkcs11/corePKCS11/source/portable/mbedtls/core_pkcs11_mbedtls.c \
    libraries/abstractions/platform/freertos/iot_clock_freertos.c \
    libraries/abstractions/platform/freertos/iot_metrics.c \
    libraries/abstractions/platform/freertos/iot_network_freertos.c \
    libraries/abstractions/platform/freertos/iot_threads_freertos.c \
    libraries/abstractions/transport/secure_sockets/transport_secure_sockets.c \
    libraries/c_sdk/standard/common/iot_init.c \
    libraries/c_sdk/standard/common/taskpool/iot_taskpool.c \
    libraries/coreMQTT/source/core_mqtt.c \
    libraries/coreMQTT/source/core_mqtt_serializer.c \
    libraries/coreMQTT/source/core_mqtt_state.c \
    libraries/freertos_plus/standard/crypto/src/iot_crypto.c \
    libraries/freertos_plus/standard/utils/src/iot_system_init.c \
    libraries/logging/iot_logging.c \
    libraries/logging/iot_logging_task_dynamic_buffers.c \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/main.c \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code/cmsis_os.c \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code/entropy_hardware_poll.c \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code/es_wifi_io.c \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code/flash_l4.c \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code/startup_stm32l475xx.s \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code/stm32l4xx_hal_msp.c \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code/stm32l4xx_hal_timebase_TIM.c \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code/stm32l4xx_it.c \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code/syscalls.c \
    vendors/st/boards/stm32l475_discovery/ports/common_io/iot_i2c.c \
    vendors/st/boards/stm32l475_discovery/ports/common_io/iot_spi.c \
    vendors/st/boards/stm32l475_discovery/ports/common_io/iot_uart.c \
    vendors/st/boards/stm32l475_discovery/ports/pkcs11/core_pkcs11_pal.c \
    vendors/st/boards/stm32l475_discovery/ports/secure_sockets/iot_secure_sockets.c \
    vendors/st/boards/stm32l475_discovery/ports/wifi/iot_wifi.c \
    vendors/st/stm32l475_discovery/BSP/B-L475E-IOT01/stm32l475e_iot01.c \
    vendors/st/stm32l475_discovery/BSP/B-L475E-IOT01/stm32l475e_iot01_tsensor.c \
    vendors/st/stm32l475_discovery/BSP/Components/es_wifi/es_wifi.c \
    vendors/st/stm32l475_discovery/BSP/Components/hts221/hts221.c \
    vendors/st/stm32l475_discovery/CMSIS/system_stm32l4xx.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_cortex.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_dma.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_flash.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_flash_ex.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_gpio.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_i2c.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_i2c_ex.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_pwr_ex.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_rcc.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_rcc_ex.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_rng.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_rtc.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_spi.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_tim.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_tim_ex.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_uart.c \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/stm32l4xx_hal_uart_ex.c

INCS := \
    freertos_kernel/include \
    freertos_kernel/portable/GCC/ARM_CM4F \
    vendors/st/stm32l475_discovery/BSP/B-L475E-IOT01 \
    vendors/st/stm32l475_discovery/BSP/Components/Common \
    vendors/st/stm32l475_discovery/BSP/Components/es_wifi \
    vendors/st/stm32l475_discovery/BSP/Components/hts221 \
    vendors/st/stm32l475_discovery/BSP/Components/lis3mdl \
    vendors/st/stm32l475_discovery/BSP/Components/lps22hb \
    vendors/st/stm32l475_discovery/BSP/Components/lsm6dsl \
    vendors/st/stm32l475_discovery/CMSIS/Include \
    vendors/st/stm32l475_discovery/CMSIS/Device/ST/STM32L4xx/Include \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/Inc \
    vendors/st/stm32l475_discovery/STM32L4xx_HAL_Driver/Inc/Legacy \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code \
    vendors/st/boards/stm32l475_discovery/aws_demos/application_code/st_code \
    demos/include \
    vendors/st/boards/stm32l475_discovery/aws_demos/config_files \
    demos/network_manager \
    libraries/c_sdk/standard/common/include/private \
    libraries/c_sdk/standard/common/include \
    libraries/abstractions/platform/include \
    libraries/abstractions/platform/freertos/include \
    libraries/abstractions/platform/include/platform \
    libraries/abstractions/secure_sockets/include \
    libraries/freertos_plus/standard/tls/include \
    libraries/freertos_plus/standard/crypto/include \
    libraries/abstractions/pkcs11/corePKCS11/source/include \
    libraries/abstractions/wifi/include \
    libraries/freertos_plus/standard/utils/include \
    libraries/logging/include \
    demos/dev_mode_key_provisioning/include \
    libraries/abstractions/common_io/include \
    libraries/coreMQTT/source/include \
    libraries/coreMQTT/source/interface \
    libraries/abstractions/backoff_algorithm/source/include \
    demos/common/pkcs11_helpers \
    libraries/abstractions/transport/secure_sockets \
    libraries/3rdparty/pkcs11 \
    libraries/3rdparty/mbedtls/include \
    libraries/3rdparty/mbedtls_config \
    libraries/3rdparty/mbedtls/include/mbedtls \
    libraries/3rdparty/mbedtls_utils

DEFS := \
    '-DMBEDTLS_CONFIG_FILE="aws_mbedtls_config.h"' \
    -DCONFIG_MEDTLS_USE_AFR_MEMORY \
    -DUSE_HAL_DRIVER \
    -DSTM32L475xx \
    -DENABLE_IOT_INFO \
    -DENABLE_IOT_ERROR \
    -DSENSOR \
    -DRFU \
    -DUSE_OFFLOAD_SSL

CPU := -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=softfp

CFLAGS := $(CPU) -std=gnu11 -g3 -O0 -ffunction-sections $(DEFS) $(addprefix -I,$(INCS)) \
    -Wno-error=implicit-function-declaration \
    -Wno-error=incompatible-pointer-types \
    -Wno-error=int-conversion \
    -MMD -MP

LDFLAGS := $(CPU) -T$(LDSCRIPT) --specs=nosys.specs -Wl,--gc-sections -z muldefs \
    -u _printf_float -Wl,-Map=$(BUILD)/aws_demos.map

OBJS := $(addprefix $(BUILD)/,$(addsuffix .o,$(basename $(SRCS))))

all: $(BUILD)/aws_demos.bin $(BUILD)/aws_demos.hex

$(BUILD)/aws_demos.elf: $(OBJS)
	$(CC) $(LDFLAGS) $^ -o $@ -lc -lm
	$(SIZE) $@

$(BUILD)/%.bin: $(BUILD)/%.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/%.hex: $(BUILD)/%.elf
	$(OBJCOPY) -O ihex $< $@

$(BUILD)/%.o: %.c | $(KEYS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.s
	@mkdir -p $(dir $@)
	$(CC) $(CPU) -g3 -c $< -o $@

$(KEYS):
	$(error Falta $(KEYS). Cópialo de $(KEYS).example y pon el certificado y la clave del dispositivo)

clean:
	rm -rf $(BUILD)

.PHONY: all clean

-include $(OBJS:.o=.d)
