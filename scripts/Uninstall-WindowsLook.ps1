#Requires -RunAsAdministrator
$ErrorActionPreference = 'SilentlyContinue'

$guid = '{3B254778-520E-464E-8D9B-950E25C95767}'
Stop-Process -Name 'WindowsLook', 'windowslook_ml' -Force
Stop-Service -Name 'WindowsLookService' -Force
sc.exe delete WindowsLookService | Out-Null

Remove-Item "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\$guid" -Recurse -Force
Remove-Item "HKLM:\SOFTWARE\Classes\CLSID\$guid" -Recurse -Force
Remove-Item 'C:\ProgramData\Microsoft\Windows\Start Menu\Programs\WindowsLook Settings.lnk' -Force
Remove-Item 'C:\Program Files\WindowsLook' -Recurse -Force
Remove-Item 'C:\ProgramData\WindowsLook' -Recurse -Force
Remove-Item 'C:\Windows\System32\config\systemprofile\AppData\Local\WindowsLook' -Recurse -Force
Remove-Item 'C:\Windows\System32\WindowsLookCredProv.dll' -Force

Write-Host "WindowsLook Face Unlock uninstalled." -ForegroundColor Yellow
