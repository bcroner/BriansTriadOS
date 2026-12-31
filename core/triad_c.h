#ifndef TRIAD_C_H
#define TRIAD_C_H
/* C interface to the shared core, used by the macOS app and the macOS guest agent. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Strings returned as char* belong to the caller: release them with triad_free. */
void  triad_free(void *p);
char *triad_config_get(const char *key);                          /* resolved value, or NULL */
bool  triad_config_set(const char *key, const char *value);       /* saves */
char *triad_storage_dir(void);
char *triad_shared_dir(void);
char *triad_guest_disk(const char *os);
uint32_t triad_guest_vcpus(const char *os);
uint64_t triad_guest_ram_mb(const char *os);
char *triad_provision(void);                                      /* NULL on success, else the error */
char *triad_vnc_socket(const char *os);
char *triad_send_command(const char *line);                       /* NULL when nothing is running */

typedef struct triad_display triad_display;
triad_display *triad_display_open(const char *socket_path);
void     triad_display_close(triad_display *d);
bool     triad_display_connected(triad_display *d);
void     triad_display_set_active(triad_display *d, bool active);
uint64_t triad_display_serial(triad_display *d);
/* Copies the picture (0x00RRGGBB) into dst if it fits; always reports the size. */
bool     triad_display_copy(triad_display *d, uint32_t *dst, size_t dst_pixels, int *w, int *h);
void     triad_display_mac_key(triad_display *d, uint16_t mac_key_code, bool down);
void     triad_display_pointer(triad_display *d, int x, int y, uint8_t buttons);
void     triad_display_resize(triad_display *d, int w, int h);
void     triad_display_set_clipboard(triad_display *d, const char *utf8);
char    *triad_display_take_clipboard(triad_display *d);          /* NULL when nothing new */

/* Clipboard stream for macOS guests (AF_VSOCK). */
uint8_t *triad_clip_encode(const char *utf8, uint64_t sequence, size_t *len);
typedef struct triad_clip_decoder triad_clip_decoder;
triad_clip_decoder *triad_clip_decoder_new(void);
void  triad_clip_decoder_free(triad_clip_decoder *d);
bool  triad_clip_decoder_feed(triad_clip_decoder *d, const uint8_t *data, size_t len); /* false: corrupt */
char *triad_clip_decoder_next(triad_clip_decoder *d);             /* NULL when no whole frame is ready */

#ifdef __cplusplus
}
#endif
#endif
