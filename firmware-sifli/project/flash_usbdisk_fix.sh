#!/bin/bash
# 等待 COM10(磁铁)出现后烧录 main-only 清单，检查 FINAL_PASS
TOOL_DIR="/d/code/刷机工具及固件/工具/sifi_download"
LIST='D:\code\EPD_Reader\epdiy-epub\project\build_sf32-oed-epd_bc601_hcpu\list_bc601_mainonly.txt'
LOG='D:\code\EPD_Reader\epdiy-epub\project\flash_usbdisk_fix.log'
LOGU="/d/code/EPD_Reader/epdiy-epub/project/flash_usbdisk_fix.log"
cd "$TOOL_DIR" || exit 1
for attempt in $(seq 1 120); do
  if powershell -NoProfile -Command "if ([System.IO.Ports.SerialPort]::GetPortNames() -contains 'COM10') { exit 0 } else { exit 1 }"; then
    echo "attempt $attempt: COM10 present, flashing..."
    rm -f "$LOGU"
    ./ImgDownUart.exe --func 0 --port COM10 --baund 3000000 --loadram 1 --postact 1 --device SF32LB52X_NAND --file "$LIST" --log "$LOG"
    if grep -q 'FINAL_PASS' "$LOGU" 2>/dev/null; then
      echo "FLASH PASS attempt $attempt"
      exit 0
    fi
    echo "attempt $attempt failed:"
    tail -5 "$LOGU" 2>/dev/null
  else
    echo "waiting for COM10 ($attempt)"
  fi
  sleep 5
done
echo "GAVE UP: COM10 never appeared (magnet not attached)"
exit 2
