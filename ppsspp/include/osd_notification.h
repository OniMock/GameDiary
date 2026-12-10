/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — In-Game On-Screen Notification Overlay
 *
 *  Displays modern system banner:
 *  - "GameDiary Tracker ON" (Emerald Green indicator)
 *  - "GameDiary Tracker OFF" (Crimson Red indicator)
 * -------------------------------------------------------------
 */

#ifndef _PPSSPP_OSD_NOTIFICATION_H_
#define _PPSSPP_OSD_NOTIFICATION_H_

#include <psptypes.h>

#define OSD_HOOK_FAILED    0
#define OSD_HOOK_INSTALLED 1
#define OSD_HOOK_RECOVERED 2

void osd_notification_init(void);
void osd_notification_shutdown(void);
void osd_notification_show(const char *text, int is_on);
void osd_notification_set_real_time_ms(u32 now_ms);
void osd_notification_on_time_discontinuity(u32 now_ms);
int  osd_notification_is_banner_pending(void);
#ifdef B7_HOMOLOG_HARNESS
void osd_notification_homolog_feed_frame(u32 now_us);
#endif
int  osd_notification_is_active(u32 now_ms);
int  osd_notification_should_use_fallback(u32 now_ms);
void osd_notification_render(u32 now_ms);
int  osd_notification_install_hook(void);
int  osd_notification_is_hook_installed(void);
void osd_notification_render_framebuf(void *topaddr, int linesize, int pixelformat);

#ifdef TESTING
void osd_notification_test_reset_hook(void);
void osd_notification_test_simulate_hook_loss(void);
void osd_notification_test_set_enforce_psp_addr(int enforce);
void osd_notification_test_simulate_hook_frame(void *topaddr, int linesize, int pixelformat);
int  osd_notification_test_is_fallback_active(void);
u32  osd_notification_test_get_hook_count(void);
u64  osd_notification_test_get_clock_us(void);
int  osd_notification_test_get_is_on(void);
u32  osd_notification_test_get_seq_id(void);
u32  osd_notification_test_get_rendered_frames(void);
u32  osd_notification_test_get_active_rendered_us(void);
int  osd_notification_test_get_first_draw_done(void);
int  osd_notification_test_get_prev_render_valid(void);
void osd_notification_test_feed_frame(u32 now_us);
const char *osd_notification_test_get_text(void);
int  osd_notification_test_get_banner_width(void);
int  osd_notification_test_is_error_banner(void);
#endif

#endif /* _PPSSPP_OSD_NOTIFICATION_H_ */
