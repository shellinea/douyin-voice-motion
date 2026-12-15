#ifndef OFFLINE_VOICE_LANGUAGE_CONFIG_H
#define OFFLINE_VOICE_LANGUAGE_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

typedef enum {
    OFFLINE_VOICE_LANGUAGE_CHINESE = 0,
    OFFLINE_VOICE_LANGUAGE_ENGLISH,
    OFFLINE_VOICE_LANGUAGE_JAPANESE,
} offline_voice_language_t;

typedef struct {
    const char *voice_id;
    offline_voice_language_t language;
} offline_voice_language_map_t;

/*
 * Single configuration point for voice IDs whose language cannot be inferred
 * from the ID itself. Add new AIHA voice IDs here without changing the sync
 * implementation.
 *
 * Tencent 101050/101051 are WeJack/WeRose English voices. Azure-style voice
 * IDs normally contain an en-* or ja-* locale and are detected below.
 */
static const offline_voice_language_map_t OFFLINE_VOICE_LANGUAGE_MAP[] = {
    {"101050", OFFLINE_VOICE_LANGUAGE_ENGLISH},
    {"101051", OFFLINE_VOICE_LANGUAGE_ENGLISH},
    {"101057", OFFLINE_VOICE_LANGUAGE_JAPANESE},
    {"Mizuki", OFFLINE_VOICE_LANGUAGE_JAPANESE},
    {"Takumi", OFFLINE_VOICE_LANGUAGE_JAPANESE},
};

static inline bool offline_voice_id_has_locale(
    const char *voice_id,
    const char *locale
)
{
    return voice_id != NULL && locale != NULL &&
           (strncmp(voice_id, locale, strlen(locale)) == 0 ||
            strstr(voice_id, locale) != NULL);
}

static inline offline_voice_language_t offline_voice_language_from_id(
    const char *voice_id
)
{
    if (voice_id == NULL) {
        return OFFLINE_VOICE_LANGUAGE_CHINESE;
    }

    for (size_t i = 0;
         i < sizeof(OFFLINE_VOICE_LANGUAGE_MAP) /
                 sizeof(OFFLINE_VOICE_LANGUAGE_MAP[0]);
         ++i) {
        if (strcmp(voice_id, OFFLINE_VOICE_LANGUAGE_MAP[i].voice_id) == 0) {
            return OFFLINE_VOICE_LANGUAGE_MAP[i].language;
        }
    }

    if (offline_voice_id_has_locale(voice_id, "ja-JP") ||
        offline_voice_id_has_locale(voice_id, "ja_")) {
        return OFFLINE_VOICE_LANGUAGE_JAPANESE;
    }
    if (offline_voice_id_has_locale(voice_id, "en-US") ||
        offline_voice_id_has_locale(voice_id, "en-GB") ||
        offline_voice_id_has_locale(voice_id, "en-AU") ||
        offline_voice_id_has_locale(voice_id, "en-IN") ||
        offline_voice_id_has_locale(voice_id, "en_")) {
        return OFFLINE_VOICE_LANGUAGE_ENGLISH;
    }
    return OFFLINE_VOICE_LANGUAGE_CHINESE;
}

static inline const char *offline_voice_language_name(
    offline_voice_language_t language
)
{
    switch (language) {
        case OFFLINE_VOICE_LANGUAGE_ENGLISH:
            return "English";
        case OFFLINE_VOICE_LANGUAGE_JAPANESE:
            return "Japanese";
        case OFFLINE_VOICE_LANGUAGE_CHINESE:
        default:
            return "Chinese";
    }
}

#endif

