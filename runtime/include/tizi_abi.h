#ifndef TIZI_ABI_H
#define TIZI_ABI_H
#include <stdint.h>
#include <stdbool.h>
#define USER_LOGIC_MAGIC 0xDEADBEEFu
#define USER_LOGIC_VERSION 2u
#ifndef PLC_DI_COUNT
#define PLC_DI_COUNT 4u
#endif
#ifndef PLC_DO_COUNT
#define PLC_DO_COUNT 4u
#endif
typedef struct {
    uint32_t (*get_tick_ms)(void);                   /* PLC 逻辑毫秒数（暂停时冻结） */
    void (*uart_puts)(const char *s);                /* 输出字符串到 UART */
    void (*set_do)(uint8_t idx, bool val);           /* 写数字输出 */
    bool (*get_di)(uint8_t idx);                     /* 读数字输入 */
} SystemAPI_t;

/* -----------------------------------------------------------------------
 * UserLogic 接口表 — ARM 放在 Flash B 起始；Linux 导出 tizi_user_api
 * -----------------------------------------------------------------------*/
typedef struct {
    uint32_t magic;          /* USER_LOGIC_MAGIC — 校验 B 区有效性 */
    uint32_t version;        /* USER_LOGIC_VERSION */
    void (*setup)(const SystemAPI_t *api);      /* 初始化，只调用一次 */
    void (*loop)(void);                          /* 每个扫描周期调用 */
    uint8_t di_count;        /* 用户逻辑期望的 DI 数量 */
    uint8_t do_count;        /* 用户逻辑期望的 DO 数量 */
    uint16_t scan_ms;        /* 请求的扫描周期 ms，0 = 使用 Runtime 默认值 */
    /* Version 2 extension; v1 images retain run/stop compatibility. */
    int (*debug)(uint8_t op, uint16_t index, uint8_t *buffer, uint16_t *length);
} UserLogic_t;


#endif
