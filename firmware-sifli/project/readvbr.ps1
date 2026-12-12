$OutputEncoding = [Console]::OutputEncoding = [Text.Encoding]::UTF8
$path = "\\.\PhysicalDrive1"
try {
  $fs = New-Object System.IO.FileStream($path, [System.IO.FileMode]::Open,
        [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
  $buf = New-Object byte[] 4096
  $n = $fs.Read($buf, 0, 4096)
  "read $n bytes from $path"
  function Hex($b,$off,$len){ ($b[$off..($off+$len-1)] | ForEach-Object { $_.ToString('X2') }) -join ' ' }
  "sector0[0..15]   : " + (Hex $buf 0 16)
  "sig 510/511     : " + (Hex $buf 510 2)
  $bps  = [BitConverter]::ToUInt16($buf,11)
  $spc  = $buf[13]
  $rsvd = [BitConverter]::ToUInt16($buf,14)
  $nfat = $buf[16]
  $root = [BitConverter]::ToUInt16($buf,17)
  $tot16= [BitConverter]::ToUInt16($buf,19)
  $fatsz16 = [BitConverter]::ToUInt16($buf,22)
  $tot32= [BitConverter]::ToUInt32($buf,32)
  $fatsz32= [BitConverter]::ToUInt32($buf,36)
  $fstype = [Text.Encoding]::ASCII.GetString($buf,54,8)
  $fstype32 = [Text.Encoding]::ASCII.GetString($buf,82,8)
  "BPB BytsPerSec  : $bps"
  "BPB SecPerClus  : $spc"
  "BPB RsvdSecCnt  : $rsvd"
  "BPB NumFATs     : $nfat"
  "BPB RootEntCnt  : $root"
  "BPB TotSec16    : $tot16"
  "BPB FATSz16     : $fatsz16"
  "BPB TotSec32    : $tot32"
  "BPB FATSz32     : $fatsz32"
  "FSType@54       : '$fstype'"
  "FSType@82       : '$fstype32'"
  "jump[0..2]      : " + (Hex $buf 0 3)
  $fs.Close()
} catch {
  "raw read failed: $($_.Exception.Message)"
}