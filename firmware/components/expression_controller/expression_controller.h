#ifndef EXPRESSION_CONTROLLER_H
#define EXPRESSION_CONTROLLER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void expression_controller_init(void);
void expression_controller_start_loop_task(void);
void expression_controller_stop_loop_task(void);

#ifdef __cplusplus
}
#endif

#endif  // EXPRESSION_CONTROLLER_H