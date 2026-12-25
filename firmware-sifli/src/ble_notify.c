/*
 * ble_notify — BLE 广播 + 手机通知（ANCS）+ 手机对时（TIPC）。
 * 协议栈与 profile 都用 SDK 自带的（sibles / bf0_ble_ancs / bf0_ble_tipc）。
 */
#include "ble_notify.h"

#include <rtthread.h>
#include <string.h>

#include "bf0_ble_gap.h"
#include "bf0_sibles.h"
#include "bf0_sibles_advertising.h"
#include "ble_connection_manager.h"
#ifdef BSP_BLE_ANCS
#include "bf0_ble_ancs.h"
#endif
#ifdef BSP_BLE_TIMEC
#include "bf0_ble_tipc.h"
#endif
#include "time_sync.h"

extern volatile int ui_request_redraw;

#define NOTIFY_TITLE_MAX 48
#define NOTIFY_MSG_MAX   96

typedef struct
{
    uint8_t used;
    uint32_t uid;
    char title[NOTIFY_TITLE_MAX];
    char msg[NOTIFY_MSG_MAX];
} notify_item_t;

static notify_item_t s_items[BLE_NOTIFY_MAX];
static int s_head;                 /* 下一条写入位置 */
static int s_unread;
static char s_local_name[32];

SIBLES_ADVERTISING_CONTEXT_DECLAR(s_adv_ctx);

static rt_sem_t s_adv_sem;           /* 唤醒广播 worker 启动/重试 */
static int s_adv_pending;            /* worker 就绪前收到的 BLE_POWER_ON_IND */
static int s_adv_ready;              /* 广播上下文已初始化 */
static int s_adv_enabled = 1;        /* 跟随蓝牙总开关 */
static int s_adv_running;            /* 广播正在运行 */
static rt_uint8_t s_adv_stack[2048];
static struct rt_thread s_adv_thread;

static void ble_notify_adv_kick(void)
{
    if (s_adv_sem) rt_sem_release(s_adv_sem);
    else s_adv_pending = 1;
}

static uint8_t ble_notify_adv_event(uint8_t event, void *context, void *data)
{
    (void)context;
    if (event == SIBLES_ADV_EVT_ADV_STARTED)
    {
        sibles_adv_evt_startted_t *evt = (sibles_adv_evt_startted_t *)data;
        const int st = evt ? (int)evt->status : -1;
        if (st != 0)
        {
            /* 例如 0x43 GAP_ERR_COMMAND_DISALLOWED：协议栈完全就绪前启动广播被拒。
             * activity 已创建，保留 ready，由 worker 对同一 activity 重试。 */
            s_adv_running = 0;
            rt_kprintf("[ble] advertising start failed status=%d, retry\n", st);
            return 0;
        }
        if (!s_adv_enabled)
        {
            sibles_advertising_stop(s_adv_ctx);
            s_adv_running = 0;
            return 0;
        }
        s_adv_running = 1;
        rt_kprintf("[ble] advertising started\n");
    }
    else if (event == SIBLES_ADV_EVT_ADV_STOPPED)
    {
        s_adv_running = 0;
        rt_kprintf("[ble] advertising stopped\n");
    }
    return 0;
}

/* 一次完整的广播初始化 + 启动（由 worker 线程调用，不在 BLE 事件回调里阻塞）。 */
static void ble_notify_adv_start_once(void)
{
    sibles_advertising_para_t para;
    char name[31];

    memset(&para, 0, sizeof(para));
    rt_snprintf(name, sizeof(name), "%s", s_local_name[0] ? s_local_name : "EPD_Reader");

    {
        ble_gap_dev_name_t *dev_name = (ble_gap_dev_name_t *)rt_malloc(sizeof(ble_gap_dev_name_t) + strlen(name));
        if (dev_name)
        {
            dev_name->len = (uint16_t)strlen(name);
            memcpy(dev_name->name, name, dev_name->len);
            ble_gap_set_dev_name(dev_name);
            rt_free(dev_name);
        }
    }

    para.own_addr_type = GAPM_STATIC_ADDR;
    para.config.adv_mode = SIBLES_ADV_CONNECT_MODE;
    para.config.mode_config.conn_config.duration = 0x0;   /* 一直广播到被连上 */
    para.config.mode_config.conn_config.interval = 0x30;
    para.config.max_tx_pwr = 0x7F;
    para.config.is_auto_restart = 1;                      /* 断开后自动重播 */
    para.evt_handler = ble_notify_adv_event;

    para.rsp_data.completed_name = (sibles_adv_type_name_t *)rt_malloc(strlen(name) + sizeof(sibles_adv_type_name_t));
    if (para.rsp_data.completed_name)
    {
        para.rsp_data.completed_name->name_len = (uint8_t)strlen(name);
        memcpy(para.rsp_data.completed_name->name, name, para.rsp_data.completed_name->name_len);
    }
    /* 广播包本身也必须有数据：只放名字到 scan rsp、空广播包会被控制器以
     * GAP_ERR_COMMAND_DISALLOWED(0x43) 拒绝（Create advertising 之后的 Start 失败）。
     * 与 SDK 的 ANCS 示例一致，放一小段 manufacturer specific data。 */
    {
        static const uint8_t kMfgData[2] = {0x00, 0x00};
        para.adv_data.manufacturer_data = (sibles_adv_type_manufacturer_data_t *)rt_malloc(
            sizeof(sibles_adv_type_manufacturer_data_t) + sizeof(kMfgData));
        if (para.adv_data.manufacturer_data)
        {
            para.adv_data.manufacturer_data->company_id = 0xFFFF;
            para.adv_data.manufacturer_data->data_len = sizeof(kMfgData);
            memcpy(para.adv_data.manufacturer_data->additional_data, kMfgData, sizeof(kMfgData));
        }
    }

    const uint8_t ir = sibles_advertising_init(s_adv_ctx, &para);
    if (para.rsp_data.completed_name) rt_free(para.rsp_data.completed_name);
    if (para.adv_data.manufacturer_data) rt_free(para.adv_data.manufacturer_data);

    if (ir == SIBLES_ADV_NO_ERR)
    {
        s_adv_ready = 1;
        if (s_adv_enabled)
        {
            const uint8_t sr = sibles_advertising_start(s_adv_ctx);
            rt_kprintf("[ble] adv start req=%d\n", (int)sr);
        }
    }
    else
    {
        s_adv_ready = 0;
        rt_kprintf("[ble] advertising init failed (%d)\n", (int)ir);
    }
}

static void ble_notify_adv_worker(void *parameter)
{
    (void)parameter;
    while (1)
    {
        if (rt_sem_take(s_adv_sem, RT_WAITING_FOREVER) != RT_EOK)
            continue;
        /* BLE_POWER_ON_IND 只是“可以开始了”；此时协议栈可能还忙。最多重试 25 次。 */
        for (int attempt = 0; attempt < 60 && s_adv_enabled && !s_adv_running; attempt++)
        {
            if (attempt) rt_thread_mdelay(100);
            if (!s_adv_ready)
                ble_notify_adv_start_once();
            else if (s_adv_enabled && !s_adv_running)
            {
                const uint8_t sr = sibles_advertising_start(s_adv_ctx);
                rt_kprintf("[ble] adv restart req=%d\n", (int)sr);
            }
            rt_thread_mdelay(80);   /* 等 START_ADV_CNF 回来再决定是否重试 */
        }
    }
}

#ifdef BSP_BLE_ANCS
static void ble_notify_store(ble_ancs_noti_attr_t *n)
{
    notify_item_t *it;
    ble_ancs_attr_value_t *v;

    if (!n) return;
    if (n->evt_id == BLE_ANCS_EVENT_ID_NOTIFICATION_REMOVED)
    {
        for (int i = 0; i < BLE_NOTIFY_MAX; i++)
            if (s_items[i].used && s_items[i].uid == n->noti_uid) s_items[i].used = 0;
        return;
    }

    it = &s_items[s_head];
    s_head = (s_head + 1) % BLE_NOTIFY_MAX;
    memset(it, 0, sizeof(*it));
    it->used = 1;
    it->uid = n->noti_uid;

    /* 属性是变长结构：{attr_id(1), len(2), data[]}，按 3 + len 往后走 */
    v = n->value;
    for (int i = 0; i < n->attr_count && v; i++)
    {
        const uint16_t alen = v->len;
        const char *p = (const char *)v->data;
        if (v->attr_id == BLE_ANCS_NOTIFICATION_ATTR_ID_TITLE)
        {
            uint16_t n2 = alen < NOTIFY_TITLE_MAX - 1 ? alen : NOTIFY_TITLE_MAX - 1;
            memcpy(it->title, p, n2);
            it->title[n2] = 0;
        }
        else if (v->attr_id == BLE_ANCS_NOTIFICATION_ATTR_ID_MESSAGE)
        {
            uint16_t n2 = alen < NOTIFY_MSG_MAX - 1 ? alen : NOTIFY_MSG_MAX - 1;
            memcpy(it->msg, p, n2);
            it->msg[n2] = 0;
        }
        v = (ble_ancs_attr_value_t *)((uint8_t *)v + 3 + alen);
    }

    if (s_unread < BLE_NOTIFY_MAX) s_unread++;
    rt_kprintf("[ble] notify: %s | %s\n", it->title, it->msg);
    ui_request_redraw = 1;
}
#endif /* BSP_BLE_ANCS */

#ifdef BSP_BLE_ANCS
static void ble_notify_enable_ancs(uint8_t conn_idx)
{
    /* 建立加密后才能访问手机的 ANCS 服务。 */
    ble_ancs_attr_enable(BLE_ANCS_NOTIFICATION_ATTR_ID_TITLE, 1, NOTIFY_TITLE_MAX);
    ble_ancs_attr_enable(BLE_ANCS_NOTIFICATION_ATTR_ID_SUB_TITLE, 1, 32);
    ble_ancs_attr_enable(BLE_ANCS_NOTIFICATION_ATTR_ID_MESSAGE, 1, NOTIFY_MSG_MAX);
    ble_ancs_category_mask_set(BLE_ANCS_CATEGORY_ID_MASK_ALL);
    ble_ancs_cccd_enable(1);
    ble_ancs_enable(conn_idx);
}
#endif

static int ble_notify_event(uint16_t event_id, uint8_t *data, uint16_t len, uint32_t context)
{
    (void)len;
    (void)context;

    switch (event_id)
    {
    case BLE_POWER_ON_IND:
        /* 不在 BLE 事件回调里直接启广播：交给 worker 线程（与 SDK 示例一致）。 */
        s_adv_running = 0;
        s_adv_ready = 0;
        ble_notify_adv_kick();
        break;

    case BLE_GAP_CONNECTED_IND:
    {
        ble_gap_connect_ind_t *ind = (ble_gap_connect_ind_t *)data;
        if (ind) rt_kprintf("[ble] connected conn=%d\n", ind->conn_idx);
        break;
    }

    case BLE_GAP_BOND_IND:
    {
        ble_gap_bond_ind_t *evt = (ble_gap_bond_ind_t *)data;
        if (!evt) break;
#ifdef BSP_BLE_ANCS
        if (evt->info == GAPC_PAIRING_SUCCEED)
            ble_notify_enable_ancs(evt->conn_idx);
#endif
        /* TIPC 对时模块自己在 BOND/ENCRYPT 后启动并读时间。 */
        break;
    }

    case BLE_GAP_ENCRYPT_IND:
    {
        ble_gap_encrypt_ind_t *ind = (ble_gap_encrypt_ind_t *)data;
        if (!ind) break;
#ifdef BSP_BLE_ANCS
        ble_notify_enable_ancs(ind->conn_idx);
#endif
        break;
    }

#ifdef BSP_BLE_ANCS
    case BLE_ANCS_NOTIFICATION_IND:
        ble_notify_store((ble_ancs_noti_attr_t *)data);
        break;
#endif

#ifdef BSP_BLE_TIMEC
    case BLE_TIPC_CURRENT_TIME_NOTIFY:
    case BLE_TIPC_READ_CURRENT_TIME_RSP:
    {
        ble_tipc_curr_time_t *t = (ble_tipc_curr_time_t *)data;
        if (!t || t->date_time.year < 2020) break;
        /* 手机给的是手机本地时间：直接当成本机本地时间写进 RTC */
        if (time_sync_set_manual(t->date_time.year, t->date_time.month, t->date_time.day,
                                 t->date_time.hour, t->date_time.min) == 0)
            rt_kprintf("[ble] time from phone %04d-%02d-%02d %02d:%02d\n", t->date_time.year,
                       t->date_time.month, t->date_time.day, t->date_time.hour, t->date_time.min);
        break;
    }

#endif

    default:
        break;
    }
    return 0;
}
BLE_EVENT_REGISTER(ble_notify_event, (uint32_t)NULL);

void ble_notify_set_enabled(int on)
{
    s_adv_enabled = on ? 1 : 0;
    if (s_adv_enabled)
    {
        if (!s_adv_running) ble_notify_adv_kick();
        return;
    }
    if (s_adv_ready && s_adv_running)
    {
        const uint8_t r = sibles_advertising_stop(s_adv_ctx);
        rt_kprintf("[ble] adv stop req=%d\n", (int)r);
        if (r != SIBLES_ADV_NO_ERR)
            s_adv_running = 0;
    }
}

void ble_notify_init(const char *local_name)
{
    memset(s_items, 0, sizeof(s_items));
    s_head = 0;
    s_unread = 0;
    if (local_name && local_name[0])
        rt_snprintf(s_local_name, sizeof(s_local_name), "%s", local_name);
    else
        rt_snprintf(s_local_name, sizeof(s_local_name), "EPD_Reader");
    if (!s_adv_sem)
    {
        s_adv_sem = rt_sem_create("bleadv", 0, RT_IPC_FLAG_FIFO);
        if (s_adv_sem)
        {
            rt_thread_init(&s_adv_thread, "ble_adv", ble_notify_adv_worker, RT_NULL,
                           s_adv_stack, sizeof(s_adv_stack), 20, 20);
            rt_thread_startup(&s_adv_thread);
        }
    }
    if (s_adv_pending)
    {
        s_adv_pending = 0;
        ble_notify_adv_kick();
    }
#ifdef BSP_BLE_TIMEC
    ble_tipc_init(1);
#endif
}

int ble_notify_count(void)
{
    return s_unread;
}

const char *ble_notify_title(int index)
{
    if (index < 0 || index >= BLE_NOTIFY_MAX) return RT_NULL;
    const int pos = (s_head - 1 - index + BLE_NOTIFY_MAX * 2) % BLE_NOTIFY_MAX;
    return s_items[pos].used ? s_items[pos].title : RT_NULL;
}

const char *ble_notify_message(int index)
{
    if (index < 0 || index >= BLE_NOTIFY_MAX) return RT_NULL;
    const int pos = (s_head - 1 - index + BLE_NOTIFY_MAX * 2) % BLE_NOTIFY_MAX;
    return s_items[pos].used ? s_items[pos].msg : RT_NULL;
}

void ble_notify_clear(void)
{
    s_unread = 0;
}
