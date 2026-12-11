/*
 * hbc_remote_input.h - a pointer and buttons from the PC (HBCI), for apps
 * that link the agent: Porthole or `hbc.py input` as one more controller.
 *
 * hbc_agent.h includes it; hbc_agent_input_poll() fills the struct below
 * once per frame. The protocol is in docs/devnet.md (HBCI).
 *
 * GPL v2 or later, as the rest of the agent.
 */
#ifndef HBC_REMOTE_INPUT_H
#define HBC_REMOTE_INPUT_H
#include <stdint.h>
#include <stdbool.h>

/* Wire buttons (not WPAD masks). Coordinates cover 0..65535 inclusive. */
#define HBC_INPUT_A     (1u << 0)
#define HBC_INPUT_B     (1u << 1)
#define HBC_INPUT_HOME  (1u << 2)
#define HBC_INPUT_UP    (1u << 3)
#define HBC_INPUT_DOWN  (1u << 4)
#define HBC_INPUT_LEFT  (1u << 5)
#define HBC_INPUT_RIGHT (1u << 6)
#define HBC_INPUT_PLUS  (1u << 7)
#define HBC_INPUT_MINUS (1u << 8)
#define HBC_INPUT_1     (1u << 9)
#define HBC_INPUT_2     (1u << 10)
#define HBC_INPUT_BUTTONS 0x7ffu

typedef struct {
	uint16_t x, y;
	uint16_t down, held, up;
	bool active, pointing;
} hbc_remote_input;
#endif
