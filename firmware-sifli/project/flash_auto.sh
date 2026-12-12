#!/bin/bash
# 自动识别 CH340 端口后烧录 main-only 清单，等设备可烧录窗口，检查 FINAL_PASS
TOOL_DIR="/d/code/刷机工具及固件/工具/sifi_download"
LIST='D:\code\EPD_Reader\epdiy-epub\project\build_sf32-oed-epd_bc601_hcpu\list_bc601_mainonly.txt'
LOGU="/d/code/EPD_Reader/epdiy-epub/project/flash_usbdiag.log"
LOGT='D:\code\EPD_Reader\epdiy-epub\project\flash_usbdiag.log'
cd "$TOOL_DIR" || exit 1
for attempt in $(seq 1 60); do
  PORT=$(powershell -NoProfile -ExecutionPolicy Bypass -File '/d/code/EPD_Reader/epdiy-epub/project/find_ch340.ps1' 2>/dev/null | tr -d '\r\n')
  if [ -n "$PORT" ]; then
    echo "attempt $attempt: CH340 at $PORT, flashing..."
    rm -f "$LOGU"
    ./ImgDownUart.exe --func 0 --port "$PORT" --baund 3000000 --loadram 1 --postact 1 \
      --device SF32LB52X_NAND --file "$LIST" --log "$LOGT" > /dev/null 2>&1
    if grep -q 'FINAL_PASS' "$LOGU" 2>/dev/null; then
      echo "FLASH PASS attempt $attempt on $PORT"
      exit 0
    fi
    echo "attempt $attempt failed:"; tail -3 "$LOGU" 2>/dev/null
  else
    echo "waiting for CH340 ($attempt)"
  fi
  sleep 4
done
echo "GAVE UP"
exit 2
