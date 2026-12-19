# 烧录 stm32-sensor.hex（ST-Link SWD）
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$hex = "$root\build\stm32_sensor.hex"

if (-not (Test-Path $hex)) {
    throw "missing $hex - run build.ps1 first"
}

STM32_Programmer_CLI -c port=SWD freq=4000 -w $hex -v -rst
