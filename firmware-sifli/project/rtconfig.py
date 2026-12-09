import os

SIFLI_SDK=os.getenv('SIFLI_SDK')
TARGET_NAME = 'bf0_ap'
WERROR = True
JLINK_DEVICE = 'SF32LB52X_NAND'
CORE = "HCPU"
CHIP = 'SF32LB52X'

# BC-601：app 纯 XIP —— 覆盖 SDK 为 main 选中的 chip 链接模板，改走仓库内的
# sf32-oed-epd_bc601/link.jinja2（不生成 .retm_data，见 Kconfig BC601_APP_PURE_XIP）。
# rtconfig 会被 SDK 以模块方式导入执行，这里不能起副作用（不 import 本仓库其它模块，
# 避免工程目录里的同名模块被遮蔽），只做路径计算。
#
# 机制：SDK building.py 末尾的 [BC-601] 扩展会在每次 PrepareBuilding 之后检查
# 本变量（BC601_LINK_TEMPLATE）；存在时把它作为链接模板/链接脚本源。这是因为
# GetLinkScript() 不会查工程 board 目录、且会无条件重写 LINK_SCRIPT。
BC601_LINK_TEMPLATE = os.path.normpath(os.path.join(
    os.path.dirname(os.path.abspath(__file__)),
    '..', 'sf32-oed-epd_bc601', 'link.jinja2')).replace(os.sep, '/')
