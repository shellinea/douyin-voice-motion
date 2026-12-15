#ifndef __FACTORY_TEST_H__
#define __FACTORY_TEST_H__

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"


/* 生产测试状态机 */
typedef enum {
    BOOT_STATE_FACTORY_TEST_START = BIT(0),       // 开始生产测试
    // BOOT_STATE_FACTORY_TEST_NET_TEST, //网络测试
    BOOT_STATE_FACTORY_TEST_MIC_TEST = BIT(1), //麦克风测试
    BOOT_STATE_FACTORY_TEST_MIC_TEST_FAIL = BIT(2), //麦克风测试失败
    BOOT_STATE_FACTORY_TEST_MIC_TEST_FINISH = BIT(3), //麦克风测试完成

    BOOT_STATE_FACTORY_TEST_SPEAKER_TEST = BIT(4), //喇叭测试
    BOOT_STATE_FACTORY_TEST_SPEAKER_TEST_FAIL = BIT(5), //喇叭测试失败
    BOOT_STATE_FACTORY_TEST_SPEAKER_TEST_FINISH = BIT(6), //喇叭测试完成
    BOOT_STATE_FACTORY_TEST_BAT_TEST = BIT(7), //电池测试
    BOOT_STATE_FACTORY_TEST_BAT_TEST_FAIL = BIT(8), //电池测试失败
    BOOT_STATE_FACTORY_TEST_BAT_TEST_FINISH = BIT(9), //电池测试完成
    BOOT_STATE_FACTORY_TEST_NET_TEST = BIT(10), //网络测试
    BOOT_STATE_FACTORY_TEST_NET_TEST_FAIL = BIT(11), //网络测试失败
    BOOT_STATE_FACTORY_TEST_NET_TEST_FINISH = BIT(12), //网络测试完成

    BOOT_STATE_FACTORY_TEST_END = BIT(13),       // 结束生产测试
} factory_test_state_t;

void factory_test_running_flag_set(bool flag);
bool factory_test_running_flag_get();
void factory_test_event_group_set(factory_test_state_t state);
void factory_test_event_group_clear(factory_test_state_t state);
EventBits_t factory_test_event_group_get();
void factory_test_init(void);

#endif