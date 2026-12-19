# 构建 stm32-sensor（HAL + CMake + Ninja + arm-none-eabi-gcc）
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path

cmake -S $root -B "$root\build" -G Ninja `
      -DCMAKE_TOOLCHAIN_FILE="$root\cmake\arm-none-eabi.cmake" `
      -DCMAKE_BUILD_TYPE=Release

cmake --build "$root\build"

Write-Host ""
Write-Host "outputs:"
Get-ChildItem "$root\build" -File | Where-Object { $_.Extension -in '.elf', '.bin', '.hex' } |
    Select-Object Name, @{ n = 'Bytes'; e = { $_.Length } } | Format-Table -AutoSize
