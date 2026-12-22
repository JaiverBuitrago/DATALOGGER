param(
    [ValidateSet("build", "flash", "run", "monitor", "debug-crash")]
    [string]$Action = "run",
    [int]$ListenSeconds = 12,
    [string]$LogFile = ""
)

$ErrorActionPreference = "Stop"

function Resolve-NewestPath {
    param([Parameter(Mandatory)][string]$Pattern)
    $match = Resolve-Path $Pattern |
        Sort-Object { [regex]::Replace($_.Path, '\d+', { param($m) $m.Value.PadLeft(10, '0') }) } -Descending |
        Select-Object -First 1
    if (-not $match) { throw "No se encontró ruta para: $Pattern" }
    return $match.Path
}

# --- RUTAS RESUELTAS AUTOMÁTICAMENTE PARA STM32CubeIDE ---
$IDE_ROOT = if ($env:STM32CUBEIDE_ROOT) {
    $rootCandidate = (Resolve-Path $env:STM32CUBEIDE_ROOT).Path
    if (Test-Path (Join-Path $rootCandidate "stm32cubeidec.exe")) { $rootCandidate } else { (Resolve-Path (Join-Path $rootCandidate "STM32CubeIDE")).Path }
} else {
    Resolve-NewestPath "C:\ST\STM32CubeIDE*\STM32CubeIDE"
}
$CUBEIDE_EXE = (Resolve-Path (Join-Path $IDE_ROOT "stm32cubeidec.exe")).Path
$PROGRAMMER  = Resolve-NewestPath "$IDE_ROOT\plugins\com.st.stm32cube.ide.mcu.externaltools.cubeprogrammer.*\tools\bin\STM32_Programmer_CLI.exe"
$GDB_SERVER  = Resolve-NewestPath "$IDE_ROOT\plugins\com.st.stm32cube.ide.mcu.externaltools.stlink-gdb-server.*\tools\bin\ST-LINK_gdbserver.exe"
$GDB_CLIENT  = Resolve-NewestPath "$IDE_ROOT\plugins\com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32.*\tools\bin\arm-none-eabi-gdb.exe"

$WORKSPACE   = "C:\Users\josep\OneDrive\Escritorio\STMWorkSpace"
$PROJECT_DIR = (Resolve-Path "$PSScriptRoot\..").Path
$ELF_PATH    = "$WORKSPACE\PROJECTS\DATALOGGER\Debug\DATALOGGER.elf"

# --- AJUSTA ESTOS DOS PUERTOS COM SEGÚN TU ADMINISTRADOR DE DISPOSITIVOS ---
$STLINK_COM  = "COM3"   # STMicroelectronics STLink Virtual COM Port (COM1 de la Nucleo)

function Invoke-Build {
    Write-Host "[HIL] Compilando DATALOGGER/Debug..." -ForegroundColor Cyan
    & $CUBEIDE_EXE --launcher.suppressErrors -nosplash -application org.eclipse.cdt.managedbuilder.core.headlessbuild -data $WORKSPACE -build DATALOGGER/Debug
    if ($LASTEXITCODE -ne 0) { throw "Error de compilación (exit code $LASTEXITCODE)" }
}

function Invoke-Flash {
    Write-Host "[HIL] Flasheando $ELF_PATH..." -ForegroundColor Cyan
    Stop-Process -Name "ST-LINK_gdbserver" -Force -ErrorAction SilentlyContinue
    & $PROGRAMMER -c port=SWD mode=UR -w $ELF_PATH -v -rst
    if ($LASTEXITCODE -ne 0) { throw "Error al flashear la placa (exit code $LASTEXITCODE)" }
}

function Invoke-Monitor {
    Write-Host "[HIL] Capturando telemetría por $STLINK_COM durante $ListenSeconds s..." -ForegroundColor Green
    $monitorArgs = @(
        (Join-Path $PROJECT_DIR "tools\serial_monitor.py"),
        "--port", $STLINK_COM,
        "--seconds", "$ListenSeconds"
    )
    if ($LogFile) { $monitorArgs += @("--log", $LogFile) }
    & python @monitorArgs
    if ($LASTEXITCODE -ne 0) { throw "Fallo el monitor serial (exit code $LASTEXITCODE)" }
}

switch ($Action) {
    "build" { Invoke-Build }
    "flash" { Invoke-Flash }
    "monitor" { Invoke-Monitor }
    "run" {
        Invoke-Build
        Invoke-Flash
        Invoke-Monitor
    }
    "debug-crash" {
        Stop-Process -Name "ST-LINK_gdbserver" -Force -ErrorAction SilentlyContinue
        $progDir = Split-Path $PROGRAMMER
        $srv = Start-Process $GDB_SERVER -ArgumentList "-p 61234 -l 1 -d -cp `"$progDir`"" -PassThru -NoNewWindow
        Start-Sleep -Seconds 2
        try {
            & $GDB_CLIENT $ELF_PATH -batch `
                -ex "target extended-remote localhost:61234" `
                -ex "monitor reset halt" `
                -ex "b HardFault_Handler" `
                -ex "b Error_Handler" `
                -ex "c" `
                -ex "bt full" `
                -ex "p sdReady" `
                -ex "p acquisitionActive" `
                -ex "p hspi1.State"
        } finally {
            Stop-Process -Id $srv.Id -Force -ErrorAction SilentlyContinue
        }
    }
}
