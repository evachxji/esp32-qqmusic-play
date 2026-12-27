$ErrorActionPreference='Stop'
$env:GIT_CONFIG_COUNT='1'; $env:GIT_CONFIG_KEY_0='core.autocrlf'; $env:GIT_CONFIG_VALUE_0='false'
. 'C:\Espressif\tools\Microsoft.v5.5.6.PowerShell_profile.ps1'
Set-Location $PSScriptRoot
idf.py build
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if ((Get-Item build/desktop_power.bin).Length -gt 0x650000 -or
    (Get-Item build/bootloader/bootloader.bin).Length -ge 0x8000) { throw 'Image too large' }
$symbols = xtensa-esp32s3-elf-nm -C --defined-only build/desktop_power.elf
if ($LASTEXITCODE) { exit $LASTEXITCODE }
foreach ($name in 'Settings','Photos','Music','Qmi8658Ball','SquarelineDemo') {
    if (!($symbols -match " T esp_brookesia::apps::${name}::run\(\)$")) { throw "Missing $name" }
}
if ($symbols -match ' [Tt] (nvs_flash_erase|esp_ota_set_boot_partition)$') { throw 'Unsafe flash operation linked' }
Get-FileHash build/desktop_power.bin
Write-Host 'Build only. Do NOT use the generic flash commands printed by ESP-IDF.'
