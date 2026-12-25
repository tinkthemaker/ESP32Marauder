# Start the Windows USB-CDC -> Reverse SSH Tunnel link from Cardputer (COM3) to Bjorn (172.20.2.1).
param(
    [string]$SerialPort = "COM3",
    [int]$TcpPort = 7777,
    [string]$BjornHost = "bjorn@172.20.2.1"
)

$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$bridgePy = Join-Path $scriptDir "marauder_tcp_bridge.py"

function Start-SerialBridge {
    Write-Host "[bjorn-link] Starting serial TCP bridge on $SerialPort -> 127.0.0.1:$TcpPort"
    Start-Process -FilePath "uv" -ArgumentList @("run", "--with", "pyserial", $bridgePy, "--serial-port", $SerialPort, "--port", "$TcpPort") -PassThru -NoNewWindow
}

$bridge = Start-SerialBridge
try {
  # Reopen the tunnel when it drops, restarting the relay first if it has exited.
  while ($true) {
    Start-Sleep -Seconds 1
    if ($bridge.HasExited) { $bridge = Start-SerialBridge }
    Write-Host "[bjorn-link] Opening reverse SSH tunnel to $BjornHost (remote 127.0.0.1:$TcpPort -> local 127.0.0.1:$TcpPort)"
    Write-Host "[bjorn-link] Dashboard will be live at http://172.20.2.1:8001 (Ctrl+C to stop)"
    & ssh -N -o ServerAliveInterval=15 -o ServerAliveCountMax=3 -o ExitOnForwardFailure=yes -R "${TcpPort}:127.0.0.1:${TcpPort}" $BjornHost
    Write-Host "[bjorn-link] Tunnel closed; retrying in 5s (Ctrl+C to stop)"
    Start-Sleep -Seconds 5
  }
} finally {
    if ($bridge -and -not $bridge.HasExited) {
        Write-Host "[bjorn-link] Stopping serial TCP bridge (PID $($bridge.Id))"
        & taskkill /PID $bridge.Id /T /F | Out-Null  # uv spawns python children that hold the port
    }
}
