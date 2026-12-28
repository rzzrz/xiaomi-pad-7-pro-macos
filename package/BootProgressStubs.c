// Weak fallbacks for the boot-progress ticker's optional counter imports.
#include <stdint.h>
#include <sys/types.h>
volatile uint32_t native_virtio_ready __attribute__((weak));
volatile uint32_t native_virtio_read_requests __attribute__((weak));
volatile uint32_t native_virtio_read_failures __attribute__((weak));
volatile uint64_t native_virtio_verified_blocks __attribute__((weak));
volatile uint32_t native_legacy_prepare_calls __attribute__((weak));
volatile uint32_t native_legacy_prepare_reason __attribute__((weak));
volatile uint32_t native_legacy_prepare_attempts __attribute__((weak));
char native_touch_rows[4][120] __attribute__((weak));
volatile unsigned native_touch_stage_req __attribute__((weak));
