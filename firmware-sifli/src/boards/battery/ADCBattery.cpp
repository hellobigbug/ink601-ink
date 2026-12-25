#ifndef SF32LB57X
#include "battery/ADCBattery.h"
#include "Battery.h"
#include "boards/controls/TouchControls.h"
#include <math.h>
extern "C" {
#include "rtdevice.h"
#include "board.h"
#include "battery_calculator.h"
}

rt_err_t ADCBattery::charge_event_callback(rt_device_t dev, rt_size_t size)
{
#if 0
    rt_charge_event_t event = (rt_charge_event_t)size;
    
    switch (event)
    {
        case RT_CHARGE_EVENT_DETECT:
        {
            extern rt_mq_t ui_queue;
            if (ui_queue) 
            {
                //rt_kprintf("Charge detect event\n");
                // 发送刷新充电状态的消息
                UIAction msg = MSG_UPDATE_CHARGE_STATUS;
                rt_mq_send(ui_queue, &msg, sizeof(UIAction));
            }
            break;
        }
        case RT_CHARGE_EVENT_END:
            rt_kprintf("Charge end event\n");
            break;
        default:
            break;
    }
#endif
    return RT_EOK;
}

/* 原厂放电曲线：101 项 {百分比, 电压 mV}，从 100% 往 0% 排（原厂表地址 0x1024f958）。
 * 设备没有库仑计，电量完全靠“读电压 + 查这张表 + 两点之间线性插值”算出来。
 * 顶端两项按这台机器实测的满电电压重新对齐：原表 100% 要 4190mV，可这块电池充满时
 * ADC 只读到 4134mV 左右，照原表永远停在 98%。98% 及以下完全沿用原厂数值。 */
static const uint16_t kDischargeCurve[101][2] = {
    {100, 4130}, {99, 4122}, {98, 4116}, {97, 4100}, {96, 4086}, {95, 4075}, {94, 4064},
    {93, 4055},  {92, 4046}, {91, 4038}, {90, 4030}, {89, 4024}, {88, 4017}, {87, 4012},
    {86, 4006},  {85, 4002}, {84, 3998}, {83, 3994}, {82, 3990}, {81, 3985}, {80, 3981},
    {79, 3977},  {78, 3973}, {77, 3968}, {76, 3964}, {75, 3959}, {74, 3953}, {73, 3949},
    {72, 3944},  {71, 3939}, {70, 3932}, {69, 3927}, {68, 3922}, {67, 3917}, {66, 3912},
    {65, 3906},  {64, 3900}, {63, 3895}, {62, 3890}, {61, 3884}, {60, 3879}, {59, 3874},
    {58, 3870},  {57, 3865}, {56, 3860}, {55, 3856}, {54, 3851}, {53, 3847}, {52, 3843},
    {51, 3839},  {50, 3839}, {49, 3835}, {48, 3831}, {47, 3826}, {46, 3822}, {45, 3817},
    {44, 3812},  {43, 3807}, {42, 3802}, {41, 3797}, {40, 3792}, {39, 3787}, {38, 3782},
    {37, 3777},  {36, 3772}, {35, 3767}, {34, 3762}, {33, 3757}, {32, 3752}, {31, 3747},
    {30, 3742},  {29, 3737}, {28, 3732}, {27, 3727}, {26, 3717}, {25, 3686}, {24, 3676},
    {23, 3667},  {22, 3667}, {21, 3657}, {20, 3657}, {19, 3648}, {18, 3638}, {17, 3628},
    {16, 3618},  {15, 3608}, {14, 3598}, {13, 3589}, {12, 3580}, {11, 3571}, {10, 3563},
    {9, 3555},   {8, 3546},   {7, 3538},   {6, 3530},   {5, 3522},   {4, 3514},   {3, 3506},
    {2, 3497},   {1, 3490},   {0, 3480}};

/* 电压 → 百分比：≥4190mV 记 100%，≤3480mV 记 0%，中间在相邻两点间线性插值（整数除法）。 */
static int percent_from_curve(int mv)
{
    if (mv >= (int)kDischargeCurve[0][1]) return 100;
    if (mv <= (int)kDischargeCurve[100][1]) return 0;
    for (int i = 1; i <= 100; i++)
    {
        const int v_lo = (int)kDischargeCurve[i][1];
        if (mv <= v_lo) continue;
        const int v_hi = (int)kDischargeCurve[i - 1][1];
        const int p_hi = (int)kDischargeCurve[i - 1][0];
        const int p_lo = (int)kDischargeCurve[i][0];
        if (v_hi == v_lo) return p_lo;   /* 平台上两点电压相同：直接取低的那一档 */
        return p_lo + (mv - v_lo) * (p_hi - p_lo) / (v_hi - v_lo);
    }
    return 0;
}

/* 电压读数缓存：界面每帧都会问电量，原厂也是 500ms 节流一次。 */
static float s_last_voltage = 0;
static rt_tick_t s_last_voltage_tick = 0;

ADCBattery::ADCBattery(rt_mq_t ui_queue)
{
    this->ui_queue = ui_queue;  
    s_adc_dev = rt_device_find("bat1");
    channel = 7;
    low_power = 0; // 初始化low_power为0
    if (s_adc_dev)
    {
        rt_adc_enable((rt_adc_device_t)s_adc_dev, channel);
    }
    battery_check_timer = RT_NULL;

    // 初始化电池计算器
    static const battery_calculator_config_t config = {
        .charging_table = charging_curve_table,
        .charging_table_size = charging_curve_table_size,
        .discharging_table = discharge_curve_table,
        .discharging_table_size = discharge_curve_table_size,
        .charge_filter_threshold = 50,          // 充电状态下的电压变化滤波阈值(mV)
        .discharge_filter_threshold = 50,       // 放电状态下的电压变化滤波阈值(mV)
        .filter_count = 3,                      // 滤波计数阈值
        .secondary_filter_enabled = true,       // 启用二级滤波
        .secondary_filter_weight_pre = 90,      // 上次电压权重
        .secondary_filter_weight_cur = 10       // 当前电压权重
    };
    
    int result = battery_calculator_init(&battery_calc, &config);
    if (result != BATTERY_CALC_SUCCESS) 
    {
        rt_kprintf("[ADCBattery] Failed to initialize battery calculator: %d\n", result);
    }

   
}



void ADCBattery::start_battery_monitor()
{
    battery_check_timer = rt_timer_create("battery_check", 
                                        battery_check_callback, 
                                        this,  
                                        rt_tick_from_millisecond(10000), // 10秒
                                        RT_TIMER_FLAG_PERIODIC | RT_TIMER_FLAG_SOFT_TIMER);

    if (battery_check_timer != RT_NULL) 
    {
        rt_timer_start(battery_check_timer);
        rt_kprintf("[ADCBattery] Battery check timer started\n");
    } 
    else 
    {
        rt_kprintf("[ADCBattery] Failed to create battery check timer\n");
    }
}
void ADCBattery::setup()
{
    rt_kprintf("[ADCBattery] setup completed\n");
    start_battery_monitor();
   
    // 注册事件回调函数
    rt_charge_set_rx_ind(charge_event_callback);
    rt_kprintf("[ADCBattery] Charge device found and callback registered\n");
    
}
float ADCBattery::get_voltage()
{
    if (!s_adc_dev) {
        rt_kprintf("[ADCBattery] get_voltage: s_adc_dev is NULL\n");
        return 0;
    }
    /* 原厂 battery_get_original_voltage：连读 3 次、每次间隔 1ms 取平均。 */
    const rt_tick_t now = rt_tick_get();
    if (s_last_voltage_tick && (now - s_last_voltage_tick) < rt_tick_from_millisecond(500))
        return s_last_voltage;
    rt_uint32_t sum = 0;
    for (int i = 0; i < 3; i++)
    {
        sum += rt_adc_read((rt_adc_device_t)s_adc_dev, channel);
        if (i < 2) rt_thread_mdelay(1);
    }
    s_last_voltage = (float)sum / 3.0f / 10.0f;   /* 原始值 ÷10 = mV */
    s_last_voltage_tick = now;
    return s_last_voltage;
}

int ADCBattery::get_percentage()
{
    /* 原厂 battery_get_remain_pecent：电压查 101 项放电曲线。
     * 非充电状态下电压 ≤3479mV 时先钳到 3480mV（对应 0%）。 */
    int mv = (int)(get_voltage() + 0.5f);
    if (!is_charging() && mv <= 3479) mv = 3480;
    return percent_from_curve(mv);
}

bool ADCBattery::is_charging()
{
    int pin_val = rt_pin_read(CHG_STATUS);
    return pin_val == 0;
}

void ADCBattery::stop_battery_monitor()
{
    if (battery_check_timer != RT_NULL)
    {
        rt_timer_stop(battery_check_timer);
        rt_timer_delete(battery_check_timer);
        battery_check_timer = RT_NULL;
    }
}

ADCBattery::~ADCBattery()
{
    rt_charge_set_rx_ind(RT_NULL);
    
    if (battery_check_timer != RT_NULL)
    {
        rt_timer_stop(battery_check_timer);
        rt_timer_delete(battery_check_timer);
    }
}

void ADCBattery::battery_check_callback(void* parameter)
{
    // Timer callback: only send a message, let main loop do the work.
    // Avoid ADC read / ULOG in timer thread context.
    ADCBattery* battery = static_cast<ADCBattery*>(parameter);
    if (battery && battery->ui_queue) 
    {
        UIAction msg = MSG_BATTERY_CHECK;
        rt_mq_send(battery->ui_queue, &msg, sizeof(UIAction));
    }
}

// 获取low_power状态
bool ADCBattery::get_low_power_state() 
{
    return low_power;
}

// 设置low_power状态
void ADCBattery::set_low_power_state(uint8_t state) 
{
    low_power = state;
}
#endif /* !SF32LB57X */
