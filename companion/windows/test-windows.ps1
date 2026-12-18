# Check cambot.exe on a real Windows PC: what CI cannot show.
#
# Before running this, double-click cambot.exe once from Downloads and note
# what Windows shows (SmartScreen, the Firewall prompt), then close its window.
# Then, in PowerShell, from the folder that holds cambot.exe:
#
#   powershell -ExecutionPolicy Bypass -File test-windows.ps1 [-Camera cambot-ab12]
#
# It prints results only; it changes nothing except starting and stopping
# cambot.exe. It prints no passwords or tokens.

param(
    [string]$Exe = ".\cambot.exe",
    [string]$Camera = "",   # a camera id, to try resolving <id>.local
    [int]$Port = 8799
)

$ErrorActionPreference = "Continue"
function Say($t) { Write-Host "`n== $t" -ForegroundColor Cyan }

Say "Windows"
Get-ComputerInfo -Property OsName, OsVersion, OsArchitecture | Format-List

Say "Downloaded file (Zone.Identifier = from the internet, so SmartScreen checks it)"
Get-Item $Exe | Select-Object FullName, Length | Format-List
Get-Content "$Exe" -Stream Zone.Identifier -ErrorAction SilentlyContinue
Get-AuthenticodeSignature $Exe | Select-Object Status, SignerCertificate | Format-List

Say "Start cambot.exe on port $Port"
$log = Join-Path $env:TEMP "cambot-test.log"
$p = Start-Process -FilePath $Exe -ArgumentList "--port $Port --no-browser" `
    -RedirectStandardOutput $log -PassThru -WindowStyle Hidden
$base = "http://127.0.0.1:$Port"
$up = $false
foreach ($i in 1..30) {
    try { Invoke-WebRequest "$base/" -UseBasicParsing -TimeoutSec 2 | Out-Null; $up = $true; break }
    catch { Start-Sleep -Seconds 1 }
}
Get-Content $log
if (-not $up) { Write-Host "FAIL: cambot did not answer on $base" -ForegroundColor Red }

Say "Pages"
foreach ($path in "/", "/setup/", "/setup/firmware/manifest.json") {
    try {
        $r = Invoke-WebRequest "$base$path" -UseBasicParsing -TimeoutSec 5
        "ok   $path  $($r.StatusCode)  $($r.RawContentLength) bytes"
    } catch { "FAIL $path  $($_.Exception.Message)" }
}
try {
    $m = Invoke-RestMethod "$base/setup/firmware/manifest.json"
    "firmware in the setup page: $($m.version)"
} catch {}

Say "mDNS discovery (cameras on this network)"
$h = @{ "X-Cambot-Client" = "1" }
try { Invoke-RestMethod "$base/api/app" -Headers $h | Format-List } catch { $_.Exception.Message }
try { Invoke-RestMethod "$base/api/discover" -Headers $h | ConvertTo-Json -Depth 4 } catch { $_.Exception.Message }
if ($Camera) {
    Say "Windows' own .local lookup for $Camera"
    Resolve-DnsName "$Camera.local" -ErrorAction SilentlyContinue | Format-Table Name, IPAddress
}

Say "Firewall rules Windows made for cambot.exe (from the prompt)"
Get-NetFirewallApplicationFilter -ErrorAction SilentlyContinue |
    Where-Object { $_.Program -like "*cambot*" } |
    Get-NetFirewallRule | Format-Table DisplayName, Direction, Action, Profile, Enabled
Say "Network profile (Public blocks discovery unless allowed)"
Get-NetConnectionProfile | Format-Table Name, InterfaceAlias, NetworkCategory

Say "Serial ports (plug the camera's TTL port in first)"
# CH340 on the TTL port is VID_1A86; the ESP32-S3's own USB (OTG) is VID_303A.
Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
    Where-Object { $_.InstanceId -match "VID_1A86|VID_303A" } |
    Format-Table Status, Class, FriendlyName, InstanceId -AutoSize
Get-CimInstance Win32_PnPEntity | Where-Object { $_.Name -match "CH34|COM\d" } |
    Format-Table Name, Status, ConfigManagerErrorCode

Say "Stop cambot.exe"
taskkill /F /T /PID $p.Id | Out-Null
Start-Sleep -Seconds 1
if (Get-Process -Id $p.Id -ErrorAction SilentlyContinue) { "FAIL: still running" } else { "stopped" }
Write-Host "`nSettings folder: $env:APPDATA\cambot"
