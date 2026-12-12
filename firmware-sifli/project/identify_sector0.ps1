$OutputEncoding = [Console]::OutputEncoding = [Text.Encoding]::UTF8
$path = "\\.\PhysicalDrive1"
$fs = New-Object System.IO.FileStream($path, [System.IO.FileMode]::Open,
      [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
$b = New-Object byte[] 32768
$n = $fs.Read($b,0,32768)
$fs.Close()
"read $n bytes"
$txt = [Text.Encoding]::ASCII.GetString($b)
$txt = $txt -replace '[^\x20-\x7E\r\n]','.'
"---- first 1200 printable ----"
$txt.Substring(0, [Math]::Min(1200, $txt.Length))
"---- strings of interest ----"
[regex]::Matches($txt, '[ -~]{6,}') | ForEach-Object { $_.Value } | Select-Object -Unique | Select-Object -First 40