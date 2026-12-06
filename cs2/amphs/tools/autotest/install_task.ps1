# One-time (ELEVATED): registers the "AmphsAutotest" scheduled task that runs
# run_autotest.ps1 with highest privileges, so later runs need no UAC click:
#   schtasks /run /tn AmphsAutotest
# Remove with: schtasks /delete /tn AmphsAutotest /f
$script = Join-Path $PSScriptRoot 'run_autotest.ps1'
$action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$script`""
$principal = New-ScheduledTaskPrincipal -UserId "$env:USERDOMAIN\$env:USERNAME" -LogonType Interactive -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes 30) -MultipleInstances IgnoreNew
Register-ScheduledTask -TaskName 'AmphsAutotest' -Action $action -Principal $principal -Settings $settings -Force | Out-Null
Get-ScheduledTask -TaskName 'AmphsAutotest' | Select-Object TaskName, State
