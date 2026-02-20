#ifndef LUCKFOX_LLDP_H
#define LUCKFOX_LLDP_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void lldp_init(void);
int lldp_poll_update(void);
int lldp_get_switch(char *dst, size_t len);
int lldp_get_port(char *dst, size_t len);
int lldp_start(void);
void lldp_stop(void);

#ifdef __cplusplus
}
#endif

#endif // LUCKFOX_LLDP_H
