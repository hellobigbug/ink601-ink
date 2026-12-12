#!/bin/bash
# 设备启动即卡死时，反复短间隔尝试烧录以抓 bootloader 窗口
TOOL_DIR="/d/code/刷机工具及固件/工具/sifi_download"
LIST='D:\code\EPD_Reader\epdiy-epub\project\build_sf32-oed-epd_bc601_hcpu\list_bc601_mainonly.txt'
LOGU="/d/code/EPD_Reader/epdiy-epub/project/flash_recover.log"
LOGT='D:\code\EPD_Reader\epdiy-epub\project\flash_recover.log'
cd "$TOOL_DIR" || exit 1
for attempt in $(seq 1 400); do
  PORT=$(powershell -NoProfile -ExecutionPolicy Bypass -File '/d/code/EPD_Reader/epdiy-epub/project/find_ch340.ps1' 2>/dev/null | tr -d '\r\n')
  if [ -z "$PORT" ]; then sleep 1; continue; fi
  echo "attempt $attempt on $PORT ..."
  rm -f "$LOGU"
  ./ImgDownUart.exe --func 0 --port "$PORT" --baund 3000000 --loadram 1 --postact 1 \
    --device SF32LB52X_NAND --file "$LIST" --log "$LOGT" > /dev/null 2>&1
  if grep -q 'FINAL_PASS' "$LOGU" 2>/dev/null; then
    echo "FLASH PASS attempt $attempt on $PORT"
    exit 0
  fi
  sleep 1
done
echo "GAVE UP"
exit 2
