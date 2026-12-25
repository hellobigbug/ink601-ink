/*
 * SPDX-FileCopyrightText: 2024-2025 SiFli Technologies(Nanjing) Co., Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pan.h"

#include <string.h>
#include "mem_section.h"

#include "bts2_app_inc.h"
#include "ble_connection_manager.h"
#include "bt_connection_manager.h"
#include "lcpu_config_type.h"
#include "ulog.h"
#include "bt_file.h"
#include "bt_history.h"
#include "time_sync.h"
#include "ble_notify.h"
#include "bts2_api.h"

extern volatile int ui_request_redraw;

extern void bts2_main(void);

/*---------------------------------------------------------------------------*/
/* 配置常量 */
/*---------------------------------------------------------------------------*/
#define PAN_THREAD_STACK_SIZE  4096
#define PAN_THREAD_PRIORITY    20
#define PAN_THREAD_TICK        20
#define PAN_LOCAL_NAME_MAX     32
/* 蓝牙主机栈的内存全部来自系统 SRAM 堆（bt_mem_alloc 就是 rt_malloc），初始化时
 * 一次性要环境/ATT/消息/日志缓冲加上经典栈的缓冲池，实测三十多 KB。堆不够时协议栈
 * 会在初始化中途申请失败，表现是经典 GAP 状态机一直等不到确认、约 25 秒后断言卡死。 */
#define PAN_MIN_FREE_HEAP      (24 * 1024)

/*---------------------------------------------------------------------------*/
/* 模块状态 */
/*---------------------------------------------------------------------------*/
/**
 * @brief PAN 服务运行时上下文。
 */
typedef struct
{
    rt_bool_t initialized;
    rt_bool_t stack_ready;
    rt_bool_t enabled;          /* 蓝牙 UI 总开关；栈启动期间也会记录 */
    rt_bool_t bt_connected;
    rt_bool_t pan_connected;
    rt_bool_t connect_pending;
    bt_notify_device_mac_t bd_addr;
    rt_mailbox_t mailbox;
    rt_thread_t worker;
    char local_name[PAN_LOCAL_NAME_MAX];
    char peer_name[64];
    rt_bool_t peer_name_loaded;
} pan_service_t;

static pan_service_t g_pan_service;

/* 工作线程用静态线程 + PSRAM 栈：SRAM 堆紧张时动态建线程会失败，蓝牙就起不来。 */
L2_NON_RET_BSS_SECT_BEGIN(pan_worker_stack)
L2_NON_RET_BSS_SECT(pan_worker_stack, ALIGN(8) static uint8_t s_pan_worker_stack[PAN_THREAD_STACK_SIZE]);
L2_NON_RET_BSS_SECT_END
static struct rt_thread s_pan_worker_thread;

/* 搜索/切换/历史记录的临时状态 */
static pan_scan_item_t s_scan_items[PAN_SCAN_MAX];
static volatile int s_scan_count;
static volatile int s_scan_active;
static uint8_t s_pending_mac[6];
static volatile int s_pending_connect;
static volatile int s_connecting;
static volatile rt_tick_t s_connecting_until;
static char s_hist_mac[20];
static char s_hist_name[64];
static volatile int s_hist_kind;

static void pan_mac_to_str(const uint8_t addr[6], char *out, int cap)
{
    rt_snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X",
                addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
}

static void pan_request_remote_name(const uint8_t addr[6])
{
    BTS2S_BD_ADDR bd;
    bt_addr_convert_to_bts((bd_addr_t *)addr, &bd);
    gap_rd_rmt_name_req(bts2_task_get_app_task_id(), bd);
}

static rt_bool_t pan_service_has_peer_addr(void);
static rt_err_t pan_service_post(pan_msg_t event);

static void pan_queue_hist_record(int kind, const char *mac, const char *name)
{
    s_hist_kind = kind;
    rt_strncpy(s_hist_mac, mac ? mac : "", sizeof(s_hist_mac) - 1);
    s_hist_mac[sizeof(s_hist_mac) - 1] = 0;
    rt_strncpy(s_hist_name, name ? name : "", sizeof(s_hist_name) - 1);
    s_hist_name[sizeof(s_hist_name) - 1] = 0;
    pan_service_post(PAN_MSG_HIST_RECORD);
}

static void pan_on_peer_connected(const bt_notify_device_mac_t *mac)
{
    char macstr[20];
    pan_mac_to_str(mac->addr, macstr, sizeof(macstr));

    rt_bool_t same = g_pan_service.bt_connected && pan_service_has_peer_addr() &&
                     memcmp(g_pan_service.bd_addr.addr, mac->addr, 6) == 0;
    if (!same)
    {
        g_pan_service.bd_addr = *mac;
        g_pan_service.bt_connected = RT_TRUE;
        g_pan_service.peer_name[0] = 0;
        g_pan_service.peer_name_loaded = RT_FALSE;
        s_connecting = 0;
        s_pending_connect = 0;
        if (s_scan_active)
        {
            bt_interface_stop_inquiry();
            s_scan_active = 0;
        }
        /* 历史记录由 pan_work 线程写卡，避免在蓝牙回调里做文件 I/O。 */
        pan_queue_hist_record(1, macstr, "");
        LOG_I("peer connected %s", macstr);
    }
    else
    {
        g_pan_service.bt_connected = RT_TRUE;
        return;
    }
    pan_request_remote_name(mac->addr);
}

static rt_bool_t pan_service_has_peer_addr(void)
{
    uint8_t index;

    for (index = 0; index < sizeof(g_pan_service.bd_addr.addr); index++)
    {
        if (g_pan_service.bd_addr.addr[index] != 0x00 && g_pan_service.bd_addr.addr[index] != 0xFF)
            return RT_TRUE;
    }

    return RT_FALSE;
}

static void pan_service_reset_mailbox(void)
{
    if (g_pan_service.mailbox != RT_NULL)
        rt_mb_control(g_pan_service.mailbox, RT_IPC_CMD_RESET, RT_NULL);

    g_pan_service.connect_pending = RT_FALSE;
}

/*---------------------------------------------------------------------------*/
/* 内部工具函数 */
/*---------------------------------------------------------------------------*/
/**
 * @brief 向 PAN 工作线程投递内部事件。
 * @param event 内部事件类型。
 * @return RT-Thread 错误码。
 */
static rt_err_t pan_service_post(pan_msg_t event)
{
    if (g_pan_service.mailbox == RT_NULL)
        return -RT_ERROR;

    return rt_mb_send(g_pan_service.mailbox, (rt_ubase_t)event);
}

/*---------------------------------------------------------------------------*/
/* 蓝牙事件回调 */
/*---------------------------------------------------------------------------*/
/**
 * @brief 处理蓝牙协议栈上报的公共事件和 PAN 事件。
 * @param type 事件大类。
 * @param event_id 事件编号。
 * @param data 事件负载。
 * @param data_len 事件负载长度。
 * @return 0。
 */
static int pan_service_bt_event_handle(uint16_t type, uint16_t event_id, uint8_t *data, uint16_t data_len)
{
    /* 处理 BT 公共事件。 */
    if (type == BT_NOTIFY_COMMON)
    {
        switch (event_id)
        {
        case BT_NOTIFY_COMMON_BT_STACK_READY:
            LOG_I("Bluetooth host reported stack ready");
            pan_service_post(PAN_MSG_STACK_READY);
            break;

        case BT_NOTIFY_COMMON_ACL_CONNECTED:
        {
            if (data == RT_NULL ||
                (data_len != 0 && data_len < sizeof(bt_notify_device_acl_conn_info_t)))
            {
                LOG_W("ignore malformed ACL connect event len=%d", data_len);
                break;
            }
            bt_notify_device_acl_conn_info_t *info = (bt_notify_device_acl_conn_info_t *)data;

            LOG_I("ACL connected res %d", info->res);
            if (info->res == 0)
                pan_on_peer_connected(&info->mac);
            else
                s_connecting = 0;
            break;
        }

        case BT_NOTIFY_COMMON_ACL_DISCONNECTED:
        {
            if (data == RT_NULL ||
                (data_len != 0 && data_len < sizeof(bt_notify_device_base_info_t)))
            {
                LOG_W("ignore malformed ACL disconnect event len=%d", data_len);
                break;
            }
            bt_notify_device_base_info_t *info = (bt_notify_device_base_info_t *)data;

            LOG_I("disconnected(0x%.2x:%.2x:%.2x:%.2x:%.2x:%.2x) res %d",
                  info->mac.addr[5], info->mac.addr[4], info->mac.addr[3],
                  info->mac.addr[2], info->mac.addr[1], info->mac.addr[0], info->res);
            g_pan_service.bt_connected = RT_FALSE;
            g_pan_service.pan_connected = RT_FALSE;
            s_connecting = 0;
            pan_service_reset_mailbox();
            if (s_pending_connect)
            {
                s_pending_connect = 0;
                memcpy(g_pan_service.bd_addr.addr, s_pending_mac, 6);
                s_connecting = 1;
                s_connecting_until = rt_tick_get_millisecond() + 15000;
                pan_service_post(PAN_MSG_CONNECT_TARGET);
            }
            break;
        }

        case BT_NOTIFY_COMMON_ENCRYPTION:
        {
            if (data == RT_NULL ||
                (data_len != 0 && data_len < sizeof(bt_notify_device_mac_t)))
            {
                LOG_W("ignore malformed encryption event len=%d", data_len);
                break;
            }
            bt_notify_device_mac_t *mac = (bt_notify_device_mac_t *)data;

            LOG_I("Encryption competed");
            pan_on_peer_connected(mac);
            break;
        }

        case BT_NOTIFY_COMMON_PAIR_IND:
        {
            if (data == RT_NULL ||
                (data_len != 0 && data_len < sizeof(bt_notify_device_base_info_t)))
            {
                LOG_W("ignore malformed pairing event len=%d", data_len);
                break;
            }
            bt_notify_device_base_info_t *info = (bt_notify_device_base_info_t *)data;

            LOG_I("Pairing completed %d", info->res);
            if (info->res == BTS2_SUCC)
                pan_on_peer_connected(&info->mac);
            break;
        }

        case BT_NOTIFY_COMMON_DISCOVER_IND:
        {
            if (data == RT_NULL ||
                (data_len != 0 && data_len < sizeof(bt_notify_remote_device_info_t)))
                break;
            bt_notify_remote_device_info_t *ri = (bt_notify_remote_device_info_t *)data;
            if (ri->mac.addr[0] == 0 && ri->mac.addr[1] == 0 && ri->mac.addr[2] == 0 &&
                ri->mac.addr[3] == 0 && ri->mac.addr[4] == 0 && ri->mac.addr[5] == 0)
                break;
            int slot = -1;
            for (int i = 0; i < s_scan_count; ++i)
            {
                if (memcmp(s_scan_items[i].mac, ri->mac.addr, 6) == 0) { slot = i; break; }
            }
            const int new_slot = (slot < 0 && s_scan_count < PAN_SCAN_MAX) ? s_scan_count : -1;
            if (slot < 0 && new_slot >= 0)
                slot = new_slot;
            if (slot >= 0)
            {
                pan_scan_item_t *it = &s_scan_items[slot];
                if (slot == s_scan_count)
                {
                    memset(it, 0, sizeof(*it));
                    memcpy(it->mac, ri->mac.addr, 6);
                    rt_strncpy(it->name, ri->bt_name, sizeof(it->name) - 1);
                    it->rssi = (int8_t)ri->rssi;
                    it->paired = 0;
                    /* 是否已配对 */
                    bt_cm_bonded_dev_t *b = bt_cm_get_bonded_dev();
                    if (b)
                    {
                        BTS2S_BD_ADDR bd;
                        bt_addr_convert_to_bts((bd_addr_t *)it->mac, &bd);
                        for (int k = 0; k < BT_CM_MAX_BOND; ++k)
                            if (b->info[k].is_use && bd_eq(&b->info[k].bd_addr, &bd))
                                it->paired = 1;
                    }
                    /* 填完整后再发布，界面不会读到半条记录。 */
                    s_scan_count++;
                }
                else
                {
                    /* 同一次搜索里设备再次上报：只补名字和信号，不清掉已有信息。 */
                    if (ri->bt_name[0])
                        rt_strncpy(it->name, ri->bt_name, sizeof(it->name) - 1);
                    it->rssi = (int8_t)ri->rssi;
                }
            }
            s_scan_active = 1;
            ui_request_redraw = 1;
            break;
        }

        case BT_NOTIFY_COMMON_INQUIRY_CMP:
            s_scan_active = 0;
            ui_request_redraw = 1;
            LOG_I("inquiry done, found %d", s_scan_count);
            break;

        case BT_NOTIFY_COMMON_REMOTE_NAME_RSP:
        {
            if (data == RT_NULL ||
                (data_len != 0 && data_len < sizeof(bt_notify_rmt_name_t)))
                break;
            bt_notify_rmt_name_t *rn = (bt_notify_rmt_name_t *)data;
            if (rn->res != 0 || !rn->bt_name[0])
                break;
            for (int i = 0; i < s_scan_count; ++i)
                if (memcmp(s_scan_items[i].mac, rn->mac.addr, 6) == 0)
                    rt_strncpy(s_scan_items[i].name, rn->bt_name, sizeof(s_scan_items[i].name) - 1);
            if (g_pan_service.bt_connected &&
                memcmp(g_pan_service.bd_addr.addr, rn->mac.addr, 6) == 0)
            {
                rt_strncpy(g_pan_service.peer_name, rn->bt_name, sizeof(g_pan_service.peer_name) - 1);
                g_pan_service.peer_name[sizeof(g_pan_service.peer_name) - 1] = 0;
                g_pan_service.peer_name_loaded = RT_TRUE;
            }
            char macstr[20];
            pan_mac_to_str(rn->mac.addr, macstr, sizeof(macstr));
            pan_queue_hist_record(2, macstr, rn->bt_name);
            ui_request_redraw = 1;
            break;
        }

        case BT_NOTIFY_COMMON_KEY_MISSING:
        {
            if (data == RT_NULL ||
                (data_len != 0 && data_len < sizeof(bt_notify_device_base_info_t)))
            {
                LOG_W("ignore malformed key-missing event len=%d", data_len);
                break;
            }
            bt_notify_device_base_info_t *info = (bt_notify_device_base_info_t *)data;

            LOG_I("Key missing %d", info->res);
            memset(&g_pan_service.bd_addr, 0xFF, sizeof(g_pan_service.bd_addr));
            bt_cm_delete_bonded_devs_and_linkkey(info->mac.addr);
            break;
        }

        default:
            break;
        }

        /* Store the paired phone only. PAN is connected on explicit user
         * request, after phone-side Bluetooth tethering is enabled. */
    }
    /* 处理 PAN profile 事件。 */
    else if (type == BT_NOTIFY_PAN)
    {
        switch (event_id)
        {
        case BT_NOTIFY_PAN_PROFILE_CONNECTED:
            LOG_I("pan connect successed");
            g_pan_service.connect_pending = RT_FALSE;
            g_pan_service.pan_connected = RT_TRUE;
            /* 联网后按设置自动校时（NTP，独立线程，不阻塞 PAN 工作线程）。 */
            time_sync_on_pan_connected();
            break;

        case BT_NOTIFY_PAN_PROFILE_DISCONNECTED:
            LOG_I("pan disconnect with remote device");
            g_pan_service.pan_connected = RT_FALSE;
            pan_service_reset_mailbox();
            break;

        default:
            break;
        }
    }
    /* SPP 蓝牙传文件事件转发给接收模块。 */
    else if (type == BT_NOTIFY_SPP)
    {
        bt_file_event(type, event_id, data, data_len);
    }

    return 0;
}

/*---------------------------------------------------------------------------*/
/* 工作线程 */
/*---------------------------------------------------------------------------*/
/**
 * @brief PAN 服务工作线程。
 * @param parameter 线程参数，当前未使用。
 */
static void pan_service_thread_entry(void *parameter)
{
    rt_uint32_t value = 0;

    (void)parameter;
    /* Match the SDK PAN example. sifli_ble_enable() brings up the combined
     * host/profile path and reports ready through the registered callback.
     * Do not call classic-host internals a second time from this worker. */
    while (!g_pan_service.stack_ready)
    {
        rt_err_t recv_result = rt_mb_recv(g_pan_service.mailbox, &value, 8000);
        if (recv_result == RT_EOK && value == PAN_MSG_STACK_READY)
        {
            g_pan_service.stack_ready = RT_TRUE;
            LOG_I("BT/BLE stack and profile ready");
        }
        else if (recv_result == RT_EOK && value == PAN_MSG_STACK_FAILED)
        {
            LOG_W("BT startup aborted because LCPU stayed in CPUWAIT");
            return;
        }
        else
        {
            rt_uint32_t total = 0, used = 0, max_used = 0;
            rt_memory_info(&total, &used, &max_used);
            /* 顺带看一眼 LCPU 断言标志：控制器自己炸了的话经典蓝牙命令就没人回。 */
            LOG_W("waiting for BT/BLE stack ready (heap used=%u max=%u free=%u, lcpu assert=%08x)",
                  (unsigned)used, (unsigned)max_used, (unsigned)(total - used),
                  (unsigned)(*(volatile uint32_t *)LCPU_ASSERT_INFO_ADDR));
        }
    }

    if (g_pan_service.local_name[0] != '\0')
        bt_interface_set_local_name(strlen(g_pan_service.local_name), g_pan_service.local_name);

    /* 启动期间用户可能已经把蓝牙关掉：按当前 enabled 状态应用，而不是无条件打开扫描。 */
    bt_interface_set_scan_mode(g_pan_service.enabled ? TRUE : FALSE,
                               g_pan_service.enabled ? TRUE : FALSE);
    ble_notify_set_enabled(g_pan_service.enabled ? 1 : 0);

    /* 后续循环只处理业务事件。 */
    while (1)
    {
        if (rt_mb_recv(g_pan_service.mailbox, &value, RT_WAITING_FOREVER) != RT_EOK)
            continue;

        switch (value)
        {
        case PAN_MSG_CONNECT_PAN:
            g_pan_service.connect_pending = RT_FALSE;
            if (g_pan_service.bt_connected)
                bt_interface_conn_ext((char *)&g_pan_service.bd_addr, BT_PROFILE_PAN);
            break;

        case PAN_MSG_CONNECT_TARGET:
            if (pan_service_has_peer_addr())
            {
                bt_err_t r = bt_interface_conn_ext((char *)&g_pan_service.bd_addr, BT_PROFILE_PAN);
                LOG_I("connect target result %d", (int)r);
                if (r != BT_EOK)
                    s_connecting = 0;
            }
            break;

        case PAN_MSG_HIST_RECORD:
            if (s_hist_kind == 1)
                bt_history_add_conn(s_hist_name, s_hist_mac);
            else if (s_hist_kind == 2)
                bt_history_add_name(s_hist_mac, s_hist_name);
            s_hist_kind = 0;
            break;

        default:
            break;
        }
    }
}

/*---------------------------------------------------------------------------*/
/* 对外接口 */
/*---------------------------------------------------------------------------*/
/**
 * @brief 返回设备蓝牙 Class of Device，用于声明网络设备能力。
 * @return 蓝牙设备类别值。
 */
uint32_t bt_get_class_of_device(void)
{
    /* 与 SDK 的 PAN 示例一致：网络设备 + LAP 全功能。 */
    return (uint32_t)BT_SRVCLS_NETWORK | BT_DEVCLS_LAP | BT_LAP_FULLY;
}

/**
 * @brief 初始化 PAN 服务并启动内部工作线程。
 * @param local_name 本地蓝牙名称，为空时使用默认值。
 * @return RT-Thread 错误码。
 */
rt_err_t pan_service_init(const char *local_name)
{
    if (g_pan_service.initialized)
        return g_pan_service.stack_ready ? RT_EOK : -RT_ERROR;

    memset(&g_pan_service, 0, sizeof(g_pan_service));
    g_pan_service.enabled = RT_TRUE;   /* 只有用户要开蓝牙时才会走到初始化 */

    if (local_name == RT_NULL || local_name[0] == '\0')
        local_name = "sifli_pan";

    rt_strncpy(g_pan_service.local_name, local_name, sizeof(g_pan_service.local_name) - 1);
    rt_kprintf("service init: %s\n", g_pan_service.local_name);
    {
        rt_uint32_t total = 0, used = 0, max_used = 0;
        rt_memory_info(&total, &used, &max_used);
        rt_kprintf("[BLE_DBG] heap before BT init: total=%u used=%u max=%u free=%u\n",
                   (unsigned)total, (unsigned)used, (unsigned)max_used,
                   (unsigned)(total - used));
        if ((total - used) < PAN_MIN_FREE_HEAP)
        {
            LOG_E("not enough heap for Bluetooth: free %u < %u",
                  (unsigned)(total - used), (unsigned)PAN_MIN_FREE_HEAP);
            return -RT_ENOMEM;
        }
    }
    g_pan_service.mailbox = rt_mb_create("bt_app", 4, RT_IPC_FLAG_FIFO);
    if (g_pan_service.mailbox == RT_NULL)
        return -RT_ENOMEM;

    if (rt_thread_init(&s_pan_worker_thread, "pan_worker", pan_service_thread_entry, RT_NULL,
                       s_pan_worker_stack, sizeof(s_pan_worker_stack), PAN_THREAD_PRIORITY,
                       PAN_THREAD_TICK) != RT_EOK)
    {
        rt_mb_delete(g_pan_service.mailbox);
        g_pan_service.mailbox = RT_NULL;
        return -RT_ENOMEM;
    }
    g_pan_service.worker = &s_pan_worker_thread;
    rt_kprintf("service thread created\n");
    g_pan_service.initialized = RT_TRUE;

    bt_interface_register_bt_event_notify_callback(pan_service_bt_event_handle);
    rt_thread_startup(g_pan_service.worker);

    /* LCPU probe: check whether LCPU is actually running before enabling BLE. */
    rt_kprintf("[BLE_DBG] LCPU CPUWAIT = 0x%08x (0=running, non-0=stalled)\n",
               hwp_lpsys_aon->PMR & LPSYS_AON_PMR_CPUWAIT);
    /* Controller startup is asynchronous. Start BTS2 only after LCPU leaves
     * CPUWAIT and bluetooth_init has had time to finish. Otherwise its first GAP
     * requests can run against an uninitialized controller and reset the device. */
    sifli_ble_enable();
    {
        rt_uint32_t total = 0, used = 0, max_used = 0;
        rt_memory_info(&total, &used, &max_used);
        rt_kprintf("[BLE_DBG] sifli_ble_enable() returned, heap used=%u max=%u free=%u\n",
                   (unsigned)used, (unsigned)max_used, (unsigned)(total - used));
    }
    rt_uint32_t waited_ms = 0;
    while ((hwp_lpsys_aon->PMR & LPSYS_AON_PMR_CPUWAIT) != 0 && waited_ms < 8000)
    {
        rt_thread_mdelay(50);
        waited_ms += 50;
    }
    if ((hwp_lpsys_aon->PMR & LPSYS_AON_PMR_CPUWAIT) != 0)
    {
        LOG_E("LCPU did not leave CPUWAIT within %u ms; Bluetooth startup skipped", waited_ms);
        pan_service_post(PAN_MSG_STACK_FAILED);
        return -RT_ERROR;
    }
    LOG_I("LCPU active after %u ms; controller init done by sifli_ble_enable()", waited_ms);
    /* 不要在这里再调 bts2_main()：SDK 的 PAN 示例只调 sifli_ble_enable()，
     * 经典栈由 SDK 自己拉起；重复初始化会让经典 GAP 状态机超时断言。 */

    return RT_EOK;
}

/**
 * @brief 请求发起一次 PAN 连接。
 * @return RT-Thread 错误码。
 */
rt_err_t pan_service_request_connect(void)
{
    if (!g_pan_service.initialized || !g_pan_service.bt_connected ||
        !pan_service_has_peer_addr())
        return -RT_ERROR;

    if (g_pan_service.pan_connected || g_pan_service.connect_pending)
        return RT_EOK;

    g_pan_service.connect_pending = RT_TRUE;
    if (pan_service_post(PAN_MSG_CONNECT_PAN) != RT_EOK)
    {
        g_pan_service.connect_pending = RT_FALSE;
        return -RT_ERROR;
    }

    return RT_EOK;
}

rt_err_t pan_service_set_enabled(rt_bool_t enabled)
{
    if (!g_pan_service.initialized)
        return -RT_ERROR;
    g_pan_service.enabled = enabled ? RT_TRUE : RT_FALSE;
    /* 栈还在启动：只记下目标状态，等工作线程就绪后按 enabled 应用。 */
    if (!g_pan_service.stack_ready)
        return RT_EOK;

    if (enabled)
    {
        if (g_pan_service.local_name[0] != '\0')
            bt_interface_set_local_name(strlen(g_pan_service.local_name), g_pan_service.local_name);
        bt_interface_set_scan_mode(TRUE, TRUE);
        ble_notify_set_enabled(1);
        return RT_EOK;
    }

    bt_interface_set_scan_mode(FALSE, FALSE);
    ble_notify_set_enabled(0);
    if (s_scan_active)
    {
        bt_interface_stop_inquiry();
        s_scan_active = 0;
    }
    s_pending_connect = 0;
    s_connecting = 0;

    if (pan_service_has_peer_addr())
    {
        if (g_pan_service.pan_connected)
            bt_interface_disc_ext((unsigned char *)&g_pan_service.bd_addr, BT_PROFILE_PAN);

        if (g_pan_service.bt_connected)
            bt_interface_disconnect_req((unsigned char *)&g_pan_service.bd_addr);
    }

    g_pan_service.bt_connected = RT_FALSE;
    g_pan_service.pan_connected = RT_FALSE;
    pan_service_reset_mailbox();
    return RT_EOK;
}

/**
 * @brief 查询蓝牙协议栈是否已经 ready。
 * @return RT_TRUE 表示 ready。
 */
rt_bool_t pan_service_is_ready(void)
{
    return g_pan_service.stack_ready;
}

/**
 * @brief 查询 ACL 蓝牙链路是否已建立。
 * @return RT_TRUE 表示已建立。
 */
rt_bool_t pan_service_is_bt_connected(void)
{
    return g_pan_service.bt_connected;
}

/**
 * @brief 查询 PAN profile 是否已连通。
 * @return RT_TRUE 表示已连通。
 */
rt_bool_t pan_service_is_pan_connected(void)
{
    return g_pan_service.pan_connected;
}

int pan_service_peer_name(char *out, int cap)
{
    if (!out || cap <= 0) return 0;
    out[0] = 0;
    if (!g_pan_service.bt_connected || !pan_service_has_peer_addr())
        return 0;

    if (!g_pan_service.peer_name[0] && !g_pan_service.peer_name_loaded)
    {
        char macstr[20];
        pan_mac_to_str(g_pan_service.bd_addr.addr, macstr, sizeof(macstr));
        if (!bt_history_lookup_name(macstr, g_pan_service.peer_name, sizeof(g_pan_service.peer_name)))
            g_pan_service.peer_name[0] = 0;
        g_pan_service.peer_name_loaded = RT_TRUE;
    }

    if (g_pan_service.peer_name[0])
    {
        rt_strncpy(out, g_pan_service.peer_name, cap - 1);
        out[cap - 1] = 0;
    }
    else
    {
        pan_mac_to_str(g_pan_service.bd_addr.addr, out, cap);
    }
    return 1;
}

int pan_service_peer_mac(char *out, int cap)
{
    if (!out || cap <= 0) return 0;
    out[0] = 0;
    if (!g_pan_service.bt_connected || !pan_service_has_peer_addr())
        return 0;
    pan_mac_to_str(g_pan_service.bd_addr.addr, out, cap);
    return 1;
}

int pan_service_disconnect(void)
{
    if (!g_pan_service.initialized || !g_pan_service.stack_ready)
        return -1;
    s_pending_connect = 0;
    s_connecting = 0;
    if (!pan_service_has_peer_addr())
        return -1;
    if (!g_pan_service.bt_connected && !g_pan_service.pan_connected)
        return -1;
    if (g_pan_service.pan_connected)
        bt_interface_disc_ext((unsigned char *)&g_pan_service.bd_addr, BT_PROFILE_PAN);
    return bt_interface_disconnect_req((unsigned char *)&g_pan_service.bd_addr) == 0 ? 0 : -1;
}

int pan_service_connect_device(const uint8_t mac[6])
{
    if (!g_pan_service.initialized || !g_pan_service.stack_ready || !mac)
        return -1;
    if (mac[0] == 0 && mac[1] == 0 && mac[2] == 0 &&
        mac[3] == 0 && mac[4] == 0 && mac[5] == 0)
        return -1;

    /* 连接期间停止搜索，避免查询和寻呼抢占同一套基带时序。 */
    pan_service_scan_stop();

    if (g_pan_service.bt_connected && pan_service_has_peer_addr() &&
        memcmp(g_pan_service.bd_addr.addr, mac, 6) == 0)
    {
        if (!g_pan_service.pan_connected)
            return pan_service_request_connect() == RT_EOK ? 0 : -1;
        return 0;
    }

    memcpy(s_pending_mac, mac, 6);
    s_pending_connect = 1;
    s_connecting = 1;
    s_connecting_until = rt_tick_get_millisecond() + 15000;

    if (g_pan_service.bt_connected)
    {
        /* 先断开旧设备，等 ACL 断开事件后再连新设备 */
        if (bt_interface_disconnect_req((unsigned char *)&g_pan_service.bd_addr) == 0)
            return 0;
    }

    memcpy(g_pan_service.bd_addr.addr, mac, 6);
    s_pending_connect = 0;
    if (pan_service_post(PAN_MSG_CONNECT_TARGET) != RT_EOK)
    {
        s_connecting = 0;
        return -1;
    }
    return 0;
}

int pan_service_is_connecting(void)
{
    if (!s_connecting) return 0;
    if (g_pan_service.bt_connected) { s_connecting = 0; return 0; }
    if ((rt_int32_t)(rt_tick_get_millisecond() - s_connecting_until) >= 0)
    {
        s_connecting = 0;
        return 0;
    }
    return 1;
}

int pan_service_bonded_count(void)
{
    bt_cm_bonded_dev_t *b = bt_cm_get_bonded_dev();
    if (!b) return 0;
    int n = 0;
    for (int i = 0; i < BT_CM_MAX_BOND; ++i)
        if (b->info[i].is_use) n++;
    return n;
}

int pan_service_bonded_get(int index, uint8_t mac[6], char *name, int name_cap, int *is_current)
{
    if (index < 0 || !mac) return 0;
    bt_cm_bonded_dev_t *b = bt_cm_get_bonded_dev();
    if (!b) return 0;
    int k = 0;
    for (int i = 0; i < BT_CM_MAX_BOND; ++i)
    {
        if (!b->info[i].is_use) continue;
        if (k++ != index) continue;
        bt_addr_convert(&b->info[i].bd_addr, mac);
        if (is_current)
            *is_current = (g_pan_service.bt_connected &&
                           memcmp(g_pan_service.bd_addr.addr, mac, 6) == 0) ? 1 : 0;
        if (name && name_cap > 0)
        {
            name[0] = 0;
            char macstr[20];
            pan_mac_to_str(mac, macstr, sizeof(macstr));
            bt_history_lookup_name(macstr, name, name_cap);
        }
        return 1;
    }
    return 0;
}

int pan_service_scan_start(void)
{
    if (!g_pan_service.initialized || !g_pan_service.stack_ready)
        return -1;
    if (s_scan_active)
        return 0;
    memset(s_scan_items, 0, sizeof(s_scan_items));
    s_scan_count = 0;

    bt_start_inquiry_ex_t param;
    memset(&param, 0, sizeof(param));
    param.dev_cls_mask = 0;   /* 0 = 不限制设备类别 */
    param.max_timeout = 15;   /* 15 秒 */
    param.max_rsp = PAN_SCAN_MAX;
    int8_t r = bt_interface_start_inquiry_ex(&param);
    s_scan_active = (r == 0) ? 1 : 0;
    LOG_I("scan start r=%d", (int)r);
    return (int)r;
}

void pan_service_scan_stop(void)
{
    if (s_scan_active)
    {
        bt_interface_stop_inquiry();
        s_scan_active = 0;
    }
}

int pan_service_scan_active(void)
{
    return s_scan_active ? 1 : 0;
}

int pan_service_scan_count(void)
{
    return s_scan_count;
}

const pan_scan_item_t *pan_service_scan_item(int index)
{
    if (index < 0 || index >= s_scan_count)
        return RT_NULL;
    return &s_scan_items[index];
}
