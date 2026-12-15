#pragma once

#include <stdbool.h>

#include "esp_err.h"

/**
 * Synchronize all spoken offline MP3 prompts with the current AIHA voice.
 *
 * Call once after Wi-Fi connects. Each prompt is replaced atomically, and
 * failed prompts retain their existing MP3 and resume on the next boot.
 */
esp_err_t welcome_voice_sync_once(void);

/**
 * Run the offline prompt synchronization in a dedicated worker task and wait.
 * This keeps HTTP/TLS stack usage off the application's main task.
 */
esp_err_t welcome_voice_sync_run_task(void);

/**
 * True only when the latest synchronization run replaced at least one prompt
 * and completed the entire prompt set successfully.
 */
bool welcome_voice_sync_had_updates(void);

