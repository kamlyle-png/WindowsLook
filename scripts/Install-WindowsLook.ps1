#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$guid = (Get-Content (Join-Path $root 'credprov\credprov_guid.txt') -Raw).Trim()
$installDir = 'C:\Program Files\WindowsLook'
$dataDir = 'C:\ProgramData\WindowsLook'

Write-Host "Installing WindowsLook Face Unlock for Windows 11..." -ForegroundColor Cyan

$existingSvc = Get-Service -Name 'WindowsLookService' -ErrorAction SilentlyContinue
if ($existingSvc) {
    Stop-Service -Name 'WindowsLookService' -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500
}

New-Item -Path $installDir -ItemType Directory -Force | Out-Null
New-Item -Path "$dataDir\status" -ItemType Directory -Force | Out-Null
icacls $dataDir /inheritance:r /grant:r "SYSTEM:(OI)(CI)F" "Administrators:(OI)(CI)F" | Out-Null

Copy-Item -Path (Join-Path $root 'app\*') -Destination $installDir -Recurse -Force
Copy-Item -Path (Join-Path $root 'Uninstall-WindowsLook.ps1') -Destination $installDir -Force
Copy-Item -Path (Join-Path $root 'credprov\credprov_guid.txt') -Destination $installDir -Force
Copy-Item -Path (Join-Path $root 'credprov\WindowsLookCredProv.dll') -Destination 'C:\Windows\System32\WindowsLookCredProv.dll' -Force

$cpKey = Join-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers' $guid
$clsidKey = Join-Path 'HKLM:\SOFTWARE\Classes\CLSID' $guid
$inprocKey = Join-Path $clsidKey 'InprocServer32'

New-Item -Path $cpKey -Force | Out-Null
Set-ItemProperty -Path $cpKey -Name '(default)' -Value 'WindowsLook Face Unlock'

New-Item -Path $clsidKey -Force | Out-Null
Set-ItemProperty -Path $clsidKey -Name '(default)' -Value 'WindowsLook Face Unlock'

New-Item -Path $inprocKey -Force | Out-Null
Set-ItemProperty -Path $inprocKey -Name '(default)' -Value 'C:\Windows\System32\WindowsLookCredProv.dll'
Set-ItemProperty -Path $inprocKey -Name 'ThreadingModel' -Value 'Apartment'

$pwdLessPath = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\PasswordLess\Device'
New-Item -Path $pwdLessPath -Force | Out-Null
Set-ItemProperty -Path $pwdLessPath -Name 'DevicePasswordLessBuildVersion' -Type DWord -Value 0

Write-Host "Pre-compiling OpenVINO NPU/CPU inference cache..." -ForegroundColor Cyan
Push-Location $installDir
try {
    & (Join-Path $installDir 'windowslook_ml.exe') benchmark | Out-Null
    $userCache = Join-Path $env:LOCALAPPDATA 'WindowsLook\cache'
    $sysCache = 'C:\Windows\System32\config\systemprofile\AppData\Local\WindowsLook\cache'
    if (Test-Path $userCache) {
        New-Item -Path $sysCache -ItemType Directory -Force | Out-Null
        Copy-Item -Path "$userCache\*" -Destination $sysCache -Recurse -Force
    }
} catch {
    Write-Warning "OpenVINO cache pre-warm skipped: $_"
} finally {
    Pop-Location
}

$svcExe = Join-Path $installDir 'WindowsLookService.exe'
if (-not $existingSvc) {
    sc.exe create WindowsLookService binPath= "`"$svcExe`"" start= auto DisplayName= "WindowsLook Biometric Broker Service" | Out-Null
} else {
    sc.exe config WindowsLookService binPath= "`"$svcExe`"" start= auto | Out-Null
}
Start-Service -Name 'WindowsLookService'

$startMenuDir = 'C:\ProgramData\Microsoft\Windows\Start Menu\Programs'
$lnkPath = Join-Path $startMenuDir 'WindowsLook Settings.lnk'
$wsh = New-Object -ComObject WScript.Shell
$sc = $wsh.CreateShortcut($lnkPath)
$sc.TargetPath = Join-Path $installDir 'WindowsLook.exe'
$sc.WorkingDirectory = $installDir
$sc.Description = 'WindowsLook Face Unlock Settings & Enrollment'
$sc.Save()

$bytes = [System.IO.File]::ReadAllBytes($lnkPath)
$bytes[21] = $bytes[21] -bor 0x20
[System.IO.File]::WriteAllBytes($lnkPath, $bytes)

if (-not (Get-ChildItem "$env:ProgramFiles\dotnet\shared\Microsoft.WindowsDesktop.App\8.*" -ErrorAction SilentlyContinue)) {
    Write-Host "Installing .NET 8 Desktop Runtime for WindowsLook Settings UI..." -ForegroundColor Cyan
    winget install --id Microsoft.DotNet.DesktopRuntime.8 --exact --silent --accept-package-agreements --accept-source-agreements | Out-Null
}

Write-Host "`nWindowsLook Face Unlock installed successfully!" -ForegroundColor Green
Start-Process -FilePath (Join-Path $installDir 'WindowsLook.exe') -WorkingDirectory $installDir
