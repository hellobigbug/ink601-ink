$d = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like '*VID_1A86*' } | Select-Object -First 1
if ($d -and $d.FriendlyName -match '(COM\d+)') { Write-Output $matches[1] }
