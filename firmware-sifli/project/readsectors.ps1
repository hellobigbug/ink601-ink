$OutputEncoding = [Console]::OutputEncoding = [Text.Encoding]::UTF8
$path = "\\.\PhysicalDrive1"
for ($i=0; $i -lt 4; $i++) {
  $fs = New-Object System.IO.FileStream($path, [System.IO.FileMode]::Open,
        [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
  $buf = New-Object byte[] 512
  $n = $fs.Read($buf, 0, 512)
  $fs.Close()
  $md5 = [System.Security.Cryptography.MD5]::Create()
  $h = ($md5.ComputeHash($buf) | ForEach-Object { $_.ToString('x2') }) -join ''
  $hex = ($buf[0..15] | ForEach-Object { $_.ToString('X2') }) -join ' '
  $sig = ($buf[510..511] | ForEach-Object { $_.ToString('X2') }) -join ' '
  "read#$i n=$n md5=$h head=$hex sig=$sig"
  Start-Sleep -Milliseconds 300
}
"== MBR partition entry area 446..509 (if any) =="
$fs = New-Object System.IO.FileStream($path, [System.IO.FileMode]::Open,
      [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
$b4 = New-Object byte[] 8192
$fs.Read($b4,0,8192) | Out-Null
$fs.Close()
for ($e=0; $e -lt 4; $e++) {
  $o = 446 + $e*16
  $ent = ($b4[$o..($o+15)] | ForEach-Object { $_.ToString('X2') }) -join ' '
  $type = $b4[$o+4]
  if ($type -ne 0) { "entry$e type=0x{0:X2} : $ent" -f $type }
}