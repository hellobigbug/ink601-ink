$OutputEncoding = [Console]::OutputEncoding = [Text.Encoding]::UTF8
"== Disks =="
Get-Disk | Select-Object Number,FriendlyName,@{n='SizeGB';e={[math]::Round($_.Size/1GB,3)}},PartitionStyle,BusType,OperationalStatus,IsSystem,IsBoot | Format-Table -AutoSize | Out-String -Width 160
"== Partitions =="
Get-Partition | Select-Object DiskNumber,PartitionNumber,DriveLetter,@{n='SizeMB';e={[math]::Round($_.Size/1MB,1)}},Type,Offset | Format-Table -AutoSize | Out-String -Width 160
"== Volumes =="
Get-Volume | Select-Object DriveLetter,FileSystemLabel,FileSystem,DriveType,HealthStatus,@{n='SizeMB';e={[math]::Round($_.Size/1MB,1)}},@{n='FreeMB';e={[math]::Round($_.SizeRemaining/1MB,1)}} | Format-Table -AutoSize | Out-String -Width 160
"== Disk 38F4 detail =="
Get-Disk | Where-Object { $_.BusType -eq 'USB' } | Format-List Number,FriendlyName,SerialNumber,Size,PartitionStyle,OperationalStatus,HealthStatus,BusType | Out-String -Width 160
"== Try read E: root =="
try { Get-ChildItem E:\ -ErrorAction Stop | Select-Object -First 15 Name,Length,Mode | Format-Table -AutoSize | Out-String -Width 120 } catch { "E: read failed: $($_.Exception.Message)" }