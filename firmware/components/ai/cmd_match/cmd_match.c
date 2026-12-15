#include "stdio.h"
#include "string.h"
#include "stdint.h"
#include "cmd_match.h"
#include <ctype.h>
#include "float.h"
#include "esp_heap_caps.h"
#include "qmsd_utils.h"

static cmd_deal_register_node_t* g_cmd_reg_list = NULL;

// UTF-8 解码函数，返回 Unicode 码点，并更新指针
static uint32_t utf8_to_unicode(const char** s) {
    const unsigned char* ptr = (const unsigned char*)*s;
    uint32_t codepoint = 0;
    int bytes = 0;

    if (ptr[0] < 0x80) { // 1字节 (ASCII)
        codepoint = ptr[0];
        bytes = 1;
    } else if ((ptr[0] & 0xE0) == 0xC0) { // 2字节
        codepoint = ((ptr[0] & 0x1F) << 6) | (ptr[1] & 0x3F);
        bytes = 2;
    } else if ((ptr[0] & 0xF0) == 0xE0) { // 3字节
        codepoint = ((ptr[0] & 0x0F) << 12) | ((ptr[1] & 0x3F) << 6) | (ptr[2] & 0x3F);
        bytes = 3;
    } else if ((ptr[0] & 0xF8) == 0xF0) { // 4字节
        codepoint = ((ptr[0] & 0x07) << 18) | ((ptr[1] & 0x3F) << 12) | ((ptr[2] & 0x3F) << 6) | (ptr[3] & 0x3F);
        bytes = 4;
    } else {
        // 无效 UTF-8 编码，返回特殊值 0xFFFFFFFF
        *s += 1;
        return 0xFFFFFFFF;
    }

    *s += bytes; // 移动指针
    return codepoint;
}

// 遍历 UTF-8 字符串，每次返回一个 Unicode 码点
static uint32_t utf8_next_codepoint(const char** text) {
    if (**text == '\0') {
        return 0; // 结束
    }
    return utf8_to_unicode(text);
}

/**
 * @brief Searches for a matching codepoint within a given array of keywords.
 * @return Index of the matching keyword, or -1 if none found.
 */
inline int cmd_check_key_exits(uint32_t codepoint, const uint32_t* keywords, uint8_t keywords_nums) {
    for (uint8_t i = 0; i < keywords_nums; i++) {
        if (codepoint == keywords[i]) {
            return i;
        }
    }
    return -1;
}

// 方向词可以被拓展组词
// 亮度对应的是dir_up: 亮，dir_down:暗，例如可以组成，最亮，最暗，调亮，调暗等
// 音量对应的是dir_up: 高，dir_down:低，例如可以组成，最亮，最暗，调亮，调暗等
// 匹配CMD里面的方向词，返回方向值
// 2: 增大极限值，1：增大方向，0: 未识别到方向, -1: 减小方向，-2：减小极限值
/**
 * @brief Parses the command string for a matching keyword, rules, direction, and optional value.
 * @return A command_result_t struct indicating match result, direction, and value.
 */
command_result_t cmd_deal(const char* text_in, const char* keyword, const char* dir_up, const char* dir_down, command_match_rules_t rules) {
    const char* text = text_in;
    command_result_t result = {
        .result = CMD_MATCH_NONE,
        .dir = CMD_DIR_NONE,
        .value = 0,
    };

    // 如果输入里面有NULL
    if (text_in == NULL || keyword == NULL || dir_up == NULL || dir_down == NULL) {
        return result;
    }

    //                             增,      加,    调,     升,      提,     扩,     减,     降,     缩,     到       更      最
    uint32_t increase_verbs[] = {0x589E, 0x52A0, 0x8C03, 0x5347, 0x63D0, 0x6269, 0x51CF, 0x964D, 0x7F29, 0x5230, 0x66F4, 0x6700};
    uint8_t verbs_nums = sizeof(increase_verbs) / sizeof(increase_verbs[0]);

    //                               高,      大,      强,     上
    uint32_t increase_keywords[] = {0x9AD8, 0x5927, 0x5F3A, 0x4E0A};
    uint8_t increase_keywords_nums = sizeof(increase_keywords) / sizeof(increase_keywords[0]);

    //                               低,      小,      弱,     下
    uint32_t decrease_keywords[] = {0x4F4E, 0x5C0F, 0x5F31, 0x4E0B};
    uint8_t decrease_keywords_nums = sizeof(decrease_keywords) / sizeof(decrease_keywords[0]);

    //                             到      至       为      按
    uint32_t value_keywords[] = {0x5230, 0x81F3, 0x4E3A, 0x6309};
    uint8_t value_keywords_nums = sizeof(value_keywords) / sizeof(value_keywords[0]);

    uint32_t user_dir_up_codepoint = utf8_next_codepoint(&dir_up);
    uint32_t user_dir_down_codepoint = utf8_next_codepoint(&dir_down);

    // 先判断keyword是否存在
    char* found = strstr(text_in, keyword);
    if (found == NULL) {
        return result;
    }

    if (rules == CMD_RULES_PART) {
        result.result = CMD_MATCH_NORMAL;
        return result;
    }

    if (rules == CMD_RULES_EXACT) {
        if (found == text_in) {
            result.result = CMD_MATCH_NORMAL;
        }
        return result;
    }

    uint32_t now_codepoint = 0;
    uint32_t next_codepoint = utf8_next_codepoint(&text);
    command_dir_t cmd_dir = 0;
    float digit_value = FLT_MAX;
    uint8_t extreme_exist = 0;

    while (next_codepoint != 0) {
        now_codepoint = next_codepoint;
        if (now_codepoint <= '9' && now_codepoint >= '0') {
            text -= 1;
            char* endptr = NULL;
            float value = strtof(text, &endptr);
            if (endptr != text) {
                digit_value = value;
            }
            text = endptr;
            now_codepoint = utf8_next_codepoint(&text);
        }

        next_codepoint = utf8_next_codepoint(&text);

        uint8_t extreme_value = 0;

        int verbs_index = cmd_check_key_exits(now_codepoint, increase_verbs, verbs_nums);
        // 没有找到动词
        if (verbs_index < 0) {
            continue;
        }
        // 如果是最词
        if (increase_verbs[verbs_index] == 0x6700) {
            extreme_value = 1;
        }
        // 如果是特殊词增大
        if (next_codepoint == user_dir_up_codepoint) {
            extreme_exist |= extreme_value;
            cmd_dir = CMD_DIR_UP;
            continue;
        }
        // 如果是特殊词减小
        if (next_codepoint == user_dir_down_codepoint) {
            extreme_exist |= extreme_value;
            cmd_dir = CMD_DIR_DOWN;
            continue;
        }
        // 如果是通用增大词
        if (cmd_check_key_exits(next_codepoint, increase_keywords, increase_keywords_nums) >= 0) {
            extreme_exist |= extreme_value;
            cmd_dir = CMD_DIR_UP;
            continue;
        }
        // 如果是通用减小词
        if (cmd_check_key_exits(next_codepoint, decrease_keywords, decrease_keywords_nums) >= 0) {
            extreme_exist |= extreme_value;
            cmd_dir = CMD_DIR_DOWN;
            continue;
        }
    }

    result.result = CMD_MATCH_VALUE_OR_DIR;
    if (extreme_exist) {
        if (cmd_dir == CMD_DIR_UP) {
            result.dir = CMD_DIR_MAX;
        } else if (cmd_dir == CMD_DIR_DOWN) {
            result.dir = CMD_DIR_MIN;
        }
        return result;
    }
    // 命令里没有数字
    if (digit_value == FLT_MAX) {
        result.dir = cmd_dir;
        if (cmd_dir == CMD_DIR_NONE) {
            result.result = CMD_MATCH_NONE;
        }
        return result;
    }

    // 如果有数值，而且有绝对值
    text = text_in;
    while (1) {
        now_codepoint = utf8_next_codepoint(&text);
        if (now_codepoint == 0) {
            break;
        }
        if (cmd_check_key_exits(now_codepoint, value_keywords, value_keywords_nums) < 0) {
            continue;
        }

        result.result = CMD_MATCH_VALUE_OR_DIR;
        result.dir = CMD_DIR_VALUE_EXACT;
        result.value = digit_value;
        return result;
    }

    // 命令里又有数字, 又不是绝对数, 又有方向，则为变更值
    if (cmd_dir == CMD_DIR_UP || cmd_dir == CMD_DIR_DOWN) {
        result.result = CMD_MATCH_VALUE_OR_DIR;
        result.dir = CMD_DIR_VALUE_MODIFY;
        result.value = digit_value;
        // 为调小时，则值减小
        if (cmd_dir == CMD_DIR_DOWN) {
            result.value = -result.value;
        }
        return result;
    }

    result.result = CMD_MATCH_NONE;
    return result;
}

/**
 * @brief Registers a new command by appending cmd_reg to the global linked list of commands.
 */
void cmd_deal_register(cmd_deal_register_t* cmd_reg) {
    if (cmd_reg == NULL || cmd_reg->cb == NULL) {
        return;
    }
    cmd_deal_register_node_t* node = (cmd_deal_register_node_t*)qmsd_malloc(sizeof(cmd_deal_register_node_t));
    memcpy(&node->reg, cmd_reg, sizeof(cmd_deal_register_t));
    node->next = g_cmd_reg_list;
    g_cmd_reg_list = node;
}

/**
 * @brief Iterates over all registered commands, calls cmd_deal on the input text, and invokes the callback if matched.
 */
bool cmd_deal_with_string(const char* text_in, char* answer, uint32_t answer_len) {
    cmd_deal_register_node_t* curr = g_cmd_reg_list;
    while (curr) {
        for (uint8_t i = 0; i < curr->reg.keyword_num; i++) {
            command_result_t r = cmd_deal(text_in, curr->reg.keyword[i], curr->reg.dir_up_words, curr->reg.dir_down_words, curr->reg.rules);
            if (r.result != CMD_MATCH_NONE) {
                return curr->reg.cb(curr->reg.id, r, answer, answer_len);
            }
        }
        curr = curr->next;
    }
    return false;
}
