cmake_minimum_required(VERSION 3.20)
project(stm32_sensor C ASM)

set(FW_PACK "E:/stm32/Repository/STM32Cube_FW_F1_V1.8.0" CACHE PATH "STM32Cube FW F1 pack root")
set(LD_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/ld/STM32F103XB_FLASH.ld")

set(SOURCES
    Core/Src/main.c
    Core/Src/oled.c
    Core/Src/system_stm32f1xx.c
    Core/Src/startup_stm32f103xb.s
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_cortex.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_gpio.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_gpio_ex.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_rcc.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_rcc_ex.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_flash.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_flash_ex.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_adc.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_adc_ex.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_uart.c
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_dma.c
)

add_executable(stm32_sensor.elf ${SOURCES})

target_include_directories(stm32_sensor.elf PRIVATE
    Core/Inc
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Inc
    ${FW_PACK}/Drivers/STM32F1xx_HAL_Driver/Inc/Legacy
    ${FW_PACK}/Drivers/CMSIS/Device/ST/STM32F1xx/Include
    ${FW_PACK}/Drivers/CMSIS/Include
)

target_compile_definitions(stm32_sensor.elf PRIVATE
    USE_HAL_DRIVER
    STM32F103xB
)

target_compile_options(stm32_sensor.elf PRIVATE
    -mcpu=cortex-m3
    -mthumb
    -std=gnu11
    -Wall
    -Wextra
    -ffunction-sections
    -fdata-sections
    -fno-common
    $<$<CONFIG:Debug>:-Og -g3>
    $<$<CONFIG:Release>:-Os -g3>
)

target_link_options(stm32_sensor.elf PRIVATE
    -mcpu=cortex-m3
    -mthumb
    -T${LD_SCRIPT}
    -Wl,--gc-sections
    -Wl,-Map=${CMAKE_BINARY_DIR}/stm32_sensor.map
    -Wl,--print-memory-usage
    --specs=nano.specs
    --specs=nosys.specs
)

# libm 必须放在目标文件之后链接（放在 -T 附近会导致 __errno 解析顺序问题）
target_link_libraries(stm32_sensor.elf PRIVATE m)

# 生成 .bin/.hex 并打印大小
add_custom_command(TARGET stm32_sensor.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:stm32_sensor.elf> ${CMAKE_BINARY_DIR}/stm32_sensor.bin
    COMMAND ${CMAKE_OBJCOPY} -O ihex   $<TARGET_FILE:stm32_sensor.elf> ${CMAKE_BINARY_DIR}/stm32_sensor.hex
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:stm32_sensor.elf>
    COMMENT "objcopy -> bin/hex + size"
)
