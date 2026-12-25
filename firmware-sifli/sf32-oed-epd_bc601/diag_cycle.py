# -*- coding: utf-8 -*-
"""一键：重编 hello_world → 刷诊断版 → 恢复官方 → 读 RTC 备份寄存器里的阶段标记"""
import subprocess, os, sys, time, glob

SDK   = r'D:/code/sifli-sdk'
PROJ  = SDK + '/example/get-started/hello_world/rtt/project'
BUILD = PROJ + '/build_sf32-oed-epd_bc601_hcpu'
TOOL  = SDK + '/tools/uart_download/ImgDownUart.exe'
CWD   = SDK + '/tools/uart_download'
OFF4  = r'D:\code\刷机工具及固件\.temp\list_8m_rescue.txt'
PORT  = 'COM10'
TC = r'D:\code\toolchain\arm-gnu\arm-gnu-toolchain-13.3.rel1-mingw-w64-i686-arm-none-eabi\bin'
ENV = dict(os.environ, SIFLI_SDK=SDK + '/',
           RTT_CC='gcc',
           RTT_EXEC_PATH=TC,
           PYTHONPATH=SDK + '/tools/build')
ENV['PATH'] = TC + ';' + ENV['PATH']

BKP = {'BKP7R 阶段码': '500cb04c', 'BKP8R 辅助值1': '500cb050', 'BKP9R 辅助值2': '500cb054'}

def run(cmd, cwd=None, t=600):
    return subprocess.run(cmd, cwd=cwd, env=ENV, capture_output=True, timeout=t)

def flash(lst, log, t=600):
    r = run([TOOL, '--func','0','--port',PORT,'--baund','3000000','--loadram','1',
             '--postact','1','--device','SF32LB52X_NAND','--file',lst,'--log',log], CWD, t)
    d = open(log,'rb').read().decode('gbk','replace') if os.path.exists(log) else ''
    return 'FINAL_PASS' in d

def console_alive():
    import serial
    try:
        s = serial.Serial(PORT, 1000000, timeout=0.5)
    except Exception:
        return False
    buf = b''
    for _ in range(3):
        s.write(b'\r\n'); time.sleep(0.4); buf += s.read(4096)
        if b'msh' in buf:
            break
    s.close()
    return b'msh' in buf

def capture(sec=8, baud=1000000):
    try:
        s = serial.Serial(PORT, baud, timeout=0.5)
    except Exception:
        return ''
    end = time.time() + sec; buf = b''
    while time.time() < end:
        buf += s.read(4096)
    s.close()
    return buf.decode('utf-8', 'replace')

def read_regs():
    """返回 {名称: 8位16进制值}；只读 HPSYS 域的 RTC 备份寄存器"""
    import serial
    res = {}
    try:
        s = serial.Serial(PORT, 1000000, timeout=0.6)
        s.write(b'\r\n'); time.sleep(0.3); s.read(4096)
        s.write(b'regop unlock 0000\r\n'); time.sleep(0.4); s.read(4096)
        for name, a in BKP.items():
            s.write(('regop read %s 1\r\n' % a).encode()); time.sleep(0.5)
            out = s.read(8192).decode('utf-8', 'replace')
            for l in out.splitlines():
                t = l.strip()
                if len(t) == 8 and all(c in '0123456789ABCDEFabcdef' for c in t):
                    res[name] = t.upper(); break
        s.close()
    except Exception as e:
        print('      读寄存器异常:', e)
    return res

ISSR_BITS = {0: 'HP2LP_REQ', 1: 'LP2HP_REQ', 4: 'HP_ACTIVE', 5: 'LP_ACTIVE'}
def decode_issr(v):
    if v is None:
        return '(无)'
    n = int(v, 16)
    return '%s = %s' % (v, ','.join(b for i, b in ISSR_BITS.items() if n >> i & 1) or '全0')

M_STEPS  = {0: 'SystemInit 入口', 1: 'SystemInit 寄存器配置后', 2: 'SystemInit: hw_preinit0+mpu_config 后', 3: 'SystemInit: cache 开启后',
            4: 'SystemInit 末行', 0xA: 'SystemInit: VTOR 已设置', 0xB: 'SystemInit: CPACR 已设置',
            5: 'bootloader 主流程入口', 7: 'bootloader: HAL_MspInit 后', 8: 'bootloader: 启动源判定后',
            9: 'bootloader: dfu_flash_init 返回',
            0xA: 'dfu_flash_init: 时钟配置完成', 0xB: 'dfu_flash_init: NAND(MPI2) 初始化完成', 0xC: 'dfu_flash_init: 读到有效分区表',
            0xD: 'dfu_flash_init 入口', 0xE: 'bootloader: 主程序镜像搬运完成, 即将跳转',
            0x19: 'bootloader: CLEAR_SECURITY 之后',
            0xF: 'bootloader: 无镜像可跳转'}
P_STEPS  = ['main() 入口', 'DLL2 配置前', 'HAL_MspInit 后', '外设LDO 1.8V 后', 'PSRAM 初始化后', 'FLASH2 时钟选择后',
            '首次 kprintf 返回后', '心跳打印后']
Q_STEPS  = {2: 'HCLK 240MHz 配置前', 3: '32K 晶振就绪后', 4: 'DLL 使能后', 5: 'StartGTimer 后',
            6: 'HP_PERI 切到 XT48 后', 7: 'WakeCore 返回后', 8: 'Reset_and_Halt_LCPU 后', 9: 'BSP_System_Config 后',
            0xA: 'WakeCore 探测: 读完 ISSR(未发唤醒请求)', 0xB: 'WakeCore 探测: 230us 延时后',
            0xC: 'HAL_PMU_SetWdt 后', 0xE: 'WakeCore 探测入口(尚未访问 ISSR)',
            0x10: 'LCPU 时钟选择后', 0x11: '取消低功耗请求后', 0x12: 'LRC_init 后'}
C_STEPS  = {0: '调度器启动入口', 1: '最高优先级线程已选出', 2: '目标线程已确定(即将上下文切换)',
            3: '不可能的返回点(切换后返回)',
            4: 'main 线程开始运行', 5: '组件初始化完成', 6: 'main() 返回后'}
B_STEPS  = ['进入 rt_hw_board_init', 'Cache 开启后', 'HAL_Init 后', '时钟+systick 后', 'heap 后', 'pin 后', 'usart 后', '全部完成',
            '(未用8)', '版本打印后', '定时器系统初始化后', '调度器初始化后', '应用线程创建后', '定时器线程初始化后', 'idle 线程初始化后', '即将启动调度器']

def decode(v):
    if v is None:
        return '(读取失败)'
    n = int(v, 16)
    if (n & 0xFFFF0000) == 0xBC610000:
        tag = 'B'
        st = n & 0xFF
        what = B_STEPS[st] if st < len(B_STEPS) else '第 %d 步' % st
        return '%s → rt_hw_board_init: 最后完成 [B%d] %s，卡在它的下一步' % (v, st, what)
    if (n & 0xFFFF0000) == 0xBC600000 and (n & 0xFF00) == 0x0400:
        return '%s → 组件初始化: 第 %d 个初始化函数执行中(卡在里面), 其地址见 BKP8R' % (v, n & 0xFF)
    if (n & 0xFFFF0000) == 0xBC600000 and (n & 0xFF00) == 0x0500:
        return '%s → 组件初始化: 第 %d 个初始化函数已返回' % (v, n & 0xFF)
    grp, st, npass = (n >> 8) & 0x0F, n & 0xFF, (n >> 12) & 0xF
    if (n & 0xFFFF0000) == 0xBC600000 and grp <= 3:
        tag = {0: 'M', 1: 'P', 2: 'Q', 3: 'C'}.get(grp)
        what = {0: lambda i: M_STEPS.get(i, '第 %d 步' % i),
                1: lambda i: P_STEPS[i] if i < len(P_STEPS) else '?',
                2: lambda i: Q_STEPS.get(i, '第 %d 步' % i),
                3: lambda i: C_STEPS.get(i, '第 %d 步' % i)}.get(grp, lambda i: '?')(st)
        name = {0: 'SystemInit', 1: 'HAL_PreInit 后半', 2: 'HAL_PreInit 前半', 3: '内核启动'}.get(grp, '未知组')
    elif (n & 0xFFF00000) == 0xBC610000:
        tag = 'B'
        what = B_STEPS[st] if st < len(B_STEPS) else '?'
        name = 'rt_hw_board_init'
    else:
        return '%s (非标记值)' % v
    return '%s → %s: 最后完成 [%s%X] %s，卡在它的下一步 (本次启动计数=%d)' % (v, name, tag, st, what, npass)

if __name__ == '__main__':
    print('[1/4] 重编...', flush=True)
    for pat in ('*/sifli_sdk/customer/boards/*/base/bsp_init.o',
                '*/sifli_sdk/customer/boards/*/bc601_early_debug.o',
                '*/sifli_sdk/customer/boards/*/bc601_board_init.o'):
        for p in glob.glob(os.path.join(BUILD, pat)):
            os.remove(p)
    r = run(['scons', '--board=sf32-oed-epd_bc601', '--board_search_path=D:/code/EPD_Reader/epdiy-epub', '-j8'], PROJ)
    if b'error' in (r.stdout + r.stderr).lower() and b'done building' not in r.stdout:
        print((r.stdout + r.stderr).decode('gbk', 'replace')[-1500:]); sys.exit(1)
    print('      Binary:', os.path.getsize(BUILD + '/output/main.bin'), 'B', flush=True)

    print('[2/4] 检查设备唤醒状态...', flush=True)
    if not console_alive():
        print('      !! msh 无响应：设备已待机或卡死，未执行刷写。\n'
              '         请短按电源键唤醒设备(屏幕刷新出首页)，再重新运行本脚本。')
        sys.exit(2)

    LIST = os.environ.get('DIAG_LIST', BUILD + '/list_hello_mark.txt')
    print('[2/4] 刷诊断版(%s)...' % os.path.basename(LIST), flush=True)
    if not flash(LIST, r'D:\code\刷机工具及固件\.temp\fm.log', 120):
        print('      刷入失败'); sys.exit(1)
    out = b''
    tn = time.time()
    while time.time() - tn < 9:
        try:
            c = serial.Serial(PORT, 1000000, timeout=0.5)
            end_t = time.time() + 2.0
            while time.time() < end_t:
                out += c.read(4096)
            c.close()
        except Exception:
            pass
        if out:
            break
        time.sleep(0.3)
    out = out.decode('utf-8', 'replace')
    if 'msh' in out:
        print('      !! 诊断固件未接管串口，官方固件仍在运行(msh 在线)，跳过标记读取')
        sys.exit(3)
    lines = [l.strip() for l in out.splitlines() if l.strip()]
    print('      诊断固件串口输出(%d字节, %d行):' % (len(out), len(lines)), flush=True)
    seen = []
    for l in lines:
        if l not in seen:
            seen.append(l)
            print('        %s' % l)
    if not lines:
        print('        (静默)', flush=True)

    print('[3/4] 恢复官方(4文件)...', flush=True)
    if not flash(OFF4, r'D:\code\刷机工具及固件\.temp\fr.log', 400):
        print('      恢复失败'); sys.exit(1)

    print('[4/4] 读备份寄存器...', flush=True)
    regs = {}
    for i in range(6):
        time.sleep(8 if i == 0 else 3)
        regs = read_regs()
        if 'BKP7R 阶段码' in regs:
            break
    print('\n===== 卡死点定位 =====')
    print('BKP7R =', decode(regs.get('BKP7R 阶段码')))
    print('BKP8R  辅助值1:', regs.get('BKP8R 辅助值1', '(无)'))
    print('BKP9R  辅助值2:', regs.get('BKP9R 辅助值2', '(无)'))
