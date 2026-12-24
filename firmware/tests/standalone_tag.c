#include "reply_tag.h"
#include <string.h>
#include <assert.h>
#include <stdio.h>
#define xSemaphoreTake(a,b) ((void)0)
#define xSemaphoreGive(a) ((void)0)
typedef struct {
    bool reply_has_audio;
    uint8_t xq_action_mask, set_silent_mode_mask, expression_mask;
    char expression[256];
} handle_t;
static handle_t *aiha_allinone_handle_current;
#include "claim.inc"
int main(void) {
    char out[256]={0};
    assert(!aiha_allinone_req_get_expression(out));
    for (int flags=0;flags<8;flags++){
        handle_t h={flags&1,flags&2,flags&4,1,"happy"};
        aiha_allinone_handle_current=&h;
        assert(aiha_allinone_req_get_expression(out)==(flags==0));
        assert(!aiha_allinone_req_get_expression(out));
    }
    assert(!strcmp(standalone_tag_name(out),"Happy"));
    assert(!strcmp(standalone_tag_name("quirky"),"Quirky"));
    assert(!standalone_tag_name("unknown"));
    puts("standalone claim / suppression PASS");
}
