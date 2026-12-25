# ui_new — 自研 UI 骨架

本目录独立于 `src/`，不会被现有 `src/SConscript` 的 `listdir` 循环收录，当前不参与构建。

## 文件

| 文件 | 作用 |
| --- | --- |
| `ui_app.h/.cpp` | 页面基类 `UiPage` + 页面栈/状态管理器 `UiApp`（push/pop、事件分发、tick 重绘刷屏、延迟出栈） |
| `page_home.h/.cpp` | 首页/书库：读取 `EpubListState` 占位数据，上下选择、SELECT 打开、UPGLIDE 弹出设置菜单 |
| `page_reader.h/.cpp` | 阅读页：持有 `EpubReader`，UP/DOWN 翻页，页眉（书名/页码）、页脚（节号/操作提示），局刷标记 |
| `page_menu.h/.cpp` | 弹出菜单/设置页：条目列表 + 回调，支持 overlay 面板或整页两种形态 |

## 设计约定

- **页面所有权**：`new PageHome(...)` 后 `app.push(page)`，`UiApp` 负责在 pop/析构时 `delete`。
- **绘制**：`UiApp::tick()` 自底向上调用栈内所有页面的 `draw`。非 overlay 页面必须自己 `clear_screen()`/铺底；overlay 菜单只画面板，下层页面由 UiApp 先画。
- **事件**：`UiApp::handleAction(UIAction)` 只把动作分发给栈顶页面。`NONE` 与电池类 `MSG_*` 返回 false，仍由集成层处理（保持旧主循环的电池/低电逻辑不动）。
- **返回值**：`UiEventResult::IGNORED / HANDLED / POP`。`POP` 和 `app.requestPop(n)` 都是**延迟出栈**，在 `handleEvent` 返回后才删除页面，回调里可安全调用。
- **无 BACK 动作**：`UIAction` 没有返回枚举，也没有独立返回键。骨架约定 UPGLIDE（长按）暂作返回/关闭；如硬件有更合适的键，集成层直接调 `UiApp::requestBack()` 即可。
- **页边距**：`UiApp::resetMargins()` 统一为 35/10/10/0，与现有 `main.cpp` 一致，顶部 35px 留给状态栏。
- **刷新**：页面可实现 `preferredRefresh()/getPartialRect()` 声明局刷；注意当前 `SF32PaperRenderer::flush_area()` 忽略矩形直接整屏重绘，局刷标记目前只是提示。

## 交互流程（骨架已可表达）

- 书库：UP/DOWN（或 PREV_OPTION/NEXT_OPTION）移动高亮，SELECT 打开选中书，UPGLIDE 弹出设置菜单。
- 阅读：UP/PREV_OPTION 上一页，DOWN/NEXT_OPTION 下一页，SELECT 打开阅读菜单（含“返回书库”），UPGLIDE 返回书库。
- 菜单：UP/DOWN 移动，SELECT 执行回调，UPGLIDE 关闭；“返回/关闭”项通过返回 `POP` 出栈。

## 加入构建

1. 新建 `ui_new/SConscript`：

```python
import os
from building import *

cwd = GetCurrentDir()
src = Glob('*.cpp')
# 需要 src 目录来解析 boards/controls/Actions.h 等头文件；
# Renderer/EpubList 头文件由 lib/SConscript 自动加入 CPPPATH。
CPPPATH = [cwd, os.path.join(cwd, '..', 'src')]

objs = DefineGroup('ui_new', src, depend=[''], CPPPATH=CPPPATH)
Return('objs')
```

2. 在 `project/SConscript` 中 `../src/SConscript` 那一行之后追加：

```python
objs.extend(SConscript(cwd+'/../ui_new/SConscript', variant_dir="ui_new", duplicate=0))
```

不要修改 `src/SConscript`，否则可能与现有构建顺序冲突。

## 替换 main 流程（示意）

保留 `main_task` 里的 board/renderer/filesystem/battery/按键初始化，替换 `ui_state + handleUserInteraction`：

```cpp
#include "ui_app.h"
#include "page_home.h"
#include "page_reader.h"

UiApp ui(renderer);
ui.setTouchControls(touch_controls);
PageHome *home = new PageHome(&epub_list_state);
ui.push(home);
ui.markDirty();

while (/* 原有超时条件 */)
{
    UIAction action;
    if (UiApp::pollAction(ui_queue, action, 500))
    {
        if (action == MSG_UPDATE_CHARGE_STATUS || action == MSG_BATTERY_CHECK ||
            action == MSG_DRAW_LOW_POWER_PAGE || action == MSG_DRAW_CHARGE_PAGE ||
            action == MSG_DRAW_WELCOME_PAGE)
        {
            // 保留 main.cpp 现有的电池页面/电量处理，continue
        }
        board->wakeup_filesystem();
        ui.handleAction(action);          // 页面导航
        // 后台排版轮询、SD 卡 sleep 等沿用原逻辑
    }

    ui.tick(false);                       // 只重绘不刷屏
    draw_status_bar(renderer, battery);   // 复用 main.cpp 现有函数
    renderer->flush_display();
    rt_thread_mdelay(50);
}
```

页面打开书时默认 `SELECT` 会直接构造 `PageReader(renderer, epub_list_state.epub_list[i])`，进入后按需 `new EpubReader + load()`（见 `PageReader::enter`）。若书库改为 `EpubList` 驱动，可设 `home->setOnOpenBook(...)` 接管。

## 依赖头文件

- `Renderer/Renderer.h`（lib/Epub，自动 CPPPATH）— 只依赖抽象 Renderer 接口，不直接依赖 `SF32PaperRenderer`
- `EpubList/EpubReader.h`、`EpubList/State.h`（lib/Epub）
- `boards/controls/Actions.h`（src，UIAction）
- `boards/controls/TouchControls.h`（src，仅 `ui_app.cpp` 用到 render）
- `rtthread.h`

## 已知 TODO

1. **书库数据**：`PageHome` 直接读全局 `EpubListState` 占位，尚未接 `EpubList::load("/")`；空数据时显示占位文案。
2. **正文文本接口**：`EpubReader` 只公开 `next/prev/jump_pages/render`，没有逐行取文本 API；正文完全由 `EpubReader::render()` 经 `RubbishHtmlParser` 绘制。若要自绘行/精确页眉占位，需先扩展阅读引擎（例如暴露当前页的行数据）。
3. **页边距覆盖**：`EpubReader` 首次排版时会 `set_margin_bottom(line_height+10)` 覆盖外部设置；`PageReader` 暂用相同页脚高度规避，长期应给阅读引擎加边距参数。
4. **内部刷屏**：`RubbishHtmlParser::render_page` 会 `clear_screen()`，灰度时还可能内部 `flush_display()`；会导致叠加页眉时多一次刷新，后续可给 `EpubReader` 加“只画不刷/不清屏”选项。
5. **局刷**：`SF32PaperRenderer::flush_area()` 目前忽略矩形整屏重绘；`PageReader` 的 PARTIAL 标记只是接口预留。
6. **返回键映射**：`UIAction` 无 BACK，暂用 UPGLIDE；上真机前确认按键语义（旧固件 UPGLIDE 是阅读覆盖层）。
7. **触控**：`SELECT_BOX` 未处理。旧 `SF32_TouchControls` 与 `ui_state`、`UIRegionsManager` 全局区域强耦合，新 UI 需要页面级触控区域注册/命中测试。
8. **菜单功能**：字号/字体/行距项目前只打印 TODO；接入 `reading_settings`/`font_manager` 时需配合 `EpubReader::save_anchor/restore_by_anchor`。
9. **状态栏/电池/深睡**：`draw_status_bar`、`dehydrate/hydrate`、关机超时、蓝牙图标仍留在 `main.cpp`，未纳入 `UiApp`。
10. **overlay 重绘成本**：菜单弹出时 `UiApp` 会重画下层阅读页（含 `reader->render()`），墨水屏上可能较慢；后续可缓存正文快照或跳过未变化的下层页面。
