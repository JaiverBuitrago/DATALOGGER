param(
    [ValidateSet("build", "flash", "run", "monitor", "debug-crash")]
    [string]$Action = "run",
    [int]$ListenSeconds = 12,
    [string]$LogFile = ""
)

$ErrorActionPreference = "Stop"

# --- RUTAS RESUELTAS AUTOMÁTICAMENTE PARA STM32CubeIDE 2.1.1 ---
$IDE_ROOT    = "C:\ST\STM32CubeIDE_2.1.1\STM32CubeIDE"
$CUBEIDE_EXE = "$IDE_ROOT\stm32cubeidec.exe"
$PROGRAMMER  = (Resolve-Path "$IDE_ROOT\plugins\com.st.stm32cube.ide.mcu.externaltools.cubeprogrammer.*\tools\bin\STM32_Programmer_CLI.exe").Path
$GDB_SERVER  = (Resolve-Path "$IDE_ROOT\plugins\com.st.stm32cube.ide.mcu.externaltools.stlink-gdb-server.*\tools\bin\ST-LINK_gdbserver.exe").Path
$GDB_CLIENT  = (Resolve-Path "$IDE_ROOT\plugins\com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32.*\tools\bin\arm-none-eabi-gdb.exe").Path

$WORKSPACE   = "C:\Users\josep\OneDrive\Escritorio\STMWorkSpace"
$PROJECT_DIR = (Resolve-Path "$PSScriptRoot\..").Path
$ELF_PATH    = "$WORKSPACE\PROJECTS\DATALOGGER\Debug\DATALOGGER.elf"

# --- AJUSTA ESTOS DOS PUERTOS COM SEGÚN TU ADMINISTRADOR DE DISPOSITIVOS ---
$STLINK_COM  = "COM3"   # STMicroelectronics STLink Virtual COM Port (COM1 de la Nucleo)
$THERMO_COM  = "COM5"   # Adaptador USB-RS232 conectado a PORT_5

# --- SIMULADOR THERMO PERSISTENTE ---
$THERMO_SCRIPT = Join-Path $PROJECT_DIR "ZProbe\Thermo.py"
$THERMO_LOG    = Join-Path $PROJECT_DIR "ZProbe\thermo_sim.log"

function Get-ThermoSimulatorProcess {
    Get-CimInstance Win32_Process -Filter "Name='python.exe' OR Name='pythonw.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -and ($_.CommandLine -match 'Thermo\.py') }
}

# Inicia Thermo.py SOLO si no está corriendo ya. Nunca lo detiene ni lo reinicia:
# el adaptador USB-RS232 de COM5 falla con PermissionError(13) al reabrirse demasiado rápido.
function Ensure-ThermoSimulator {
    $existing = Get-ThermoSimulatorProcess

    if ($existing) {
        Write-Host "[HIL] Thermo.py ya está en marcha (PID $($existing.ProcessId)); no se toca." -ForegroundColor DarkGreen
        return
    }

    if (-not (Test-Path $THERMO_SCRIPT)) {
        throw "No se encontró el simulador: $THERMO_SCRIPT"
    }

    Write-Host "[HIL] Thermo.py no estaba iniciado; arrancando daemon persistente en $THERMO_COM..." -ForegroundColor Yellow
    $pythonExe = (Get-Command python -ErrorAction Stop).Source

    Start-Process -FilePath $pythonExe `
        -ArgumentList @("-u", "`"$THERMO_SCRIPT`"") `
        -WorkingDirectory (Split-Path $THERMO_SCRIPT) `
        -WindowStyle Hidden `
        -RedirectStandardOutput $THERMO_LOG `
        -RedirectStandardError "$THERMO_LOG.err" | Out-Null

    # Espera a que el daemon abra COM5 (banner del simulador en el log).
    for ($i = 0; $i -lt 20; $i++) {
        Start-Sleep -Milliseconds 500
        $running = Get-ThermoSimulatorProcess
        if (-not $running) {
            throw "Thermo.py terminó al arrancar. Revisa $THERMO_LOG y $THERMO_LOG.err (COM5 puede necesitar reconectar el adaptador USB-RS232)."
        }
        if ((Test-Path $THERMO_LOG) -and
            (Select-String -Path $THERMO_LOG -Pattern "Esperando comandos" -Quiet)) {
            Write-Host "[HIL] Thermo.py listo en $THERMO_COM (log: $THERMO_LOG)." -ForegroundColor Green
            return
        }
    }

    throw "Thermo.py sigue vivo pero no abrió $THERMO_COM. Revisa $THERMO_LOG y $THERMO_LOG.err"
}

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
        Ensure-ThermoSimulator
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
