param([switch]$Lab,[string]$LanIP)
$ErrorActionPreference='Stop'
Set-Location "$PSScriptRoot/.."
$name='build-v2'
$config=(Resolve-Path ./sdkconfig).Path
if ($Lab) {
    node lab/config.mjs $LanIP
    if ($LASTEXITCODE){exit $LASTEXITCODE}
    $name='build-v2-lab'
    $config=(Resolve-Path ./build-lab-config/sdkconfig).Path
} elseif (Select-String -Quiet '^CONFIG_MOUTH_LAB=y' sdkconfig) {
    throw 'Production build must not include CONFIG_MOUTH_LAB'
} else {
    # IDF may migrate sdkconfig. Preserve the original for subsequent builds.
    New-Item -ItemType Directory -Force build-lab-config | Out-Null
    Copy-Item ./sdkconfig ./build-lab-config/release
    $config=(Resolve-Path ./build-lab-config/release).Path
}
if (!$env:ADF_PATH){$env:ADF_PATH='D:\Espressif\frameworks\esp-adf'}
if (!$env:IDF_TOOLS_PATH){$env:IDF_TOOLS_PATH='D:\Espressif'}
if (!(Get-Command idf.py -ErrorAction SilentlyContinue)) {
    . D:\Espressif\frameworks\esp-idf-v5.3.2\export.ps1
}
idf.py -B $name -D "SDKCONFIG=$($config.Replace('\','/'))" app
exit $LASTEXITCODE
