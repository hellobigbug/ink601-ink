$OutputEncoding = [Console]::OutputEncoding = [Text.Encoding]::UTF8
"== Device problem =="
$d = Get-PnpDevice | Where-Object { $_.InstanceId -like '*VID_38F4*' }
$d | Select-Object Status, Class, FriendlyName, InstanceId, Problem, ProblemDescription | Format-List | Out-String -Width 220
"== Kernel-PnP events mentioning VID_38F4 (last 40) =="
Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-PnP'} -MaxEvents 400 -ErrorAction SilentlyContinue |
  Where-Object { $_.Message -match '38F4' } |
  Select-Object -First 40 TimeCreated, Id, @{n='Msg';e={($_.Message -split "`r?`n")[0..3] -join ' | '}} |
  Format-List | Out-String -Width 220
"== Disk/usbstor/stornvme errors last 2h =="
Get-WinEvent -FilterHashtable @{LogName='System'; StartTime=(Get-Date).AddHours(-3)} -ErrorAction SilentlyContinue |
  Where-Object { $_.ProviderName -match 'disk|USB|storahci|Ntfs|volmgr' -and $_.LevelDisplayName -ne '信息' } |
  Select-Object -First 30 TimeCreated, ProviderName, Id, @{n='Msg';e={($_.Message -split "`r?`n")[0..2] -join ' | '}} |
  Format-List | Out-String -Width 220