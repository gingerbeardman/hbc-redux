/* HBCI's wire buttons as WPAD masks, for HBC's own controls.c. */
#ifndef AGENT_REMOTE_WPAD_H
#define AGENT_REMOTE_WPAD_H
#include "hbc_remote_input.h"
#include <wiiuse/wpad.h>
static inline unsigned remote_wpad(unsigned b) {
	return (b & HBC_INPUT_A ? WPAD_BUTTON_A : 0) |
		(b & HBC_INPUT_B ? WPAD_BUTTON_B : 0) |
		(b & HBC_INPUT_HOME ? WPAD_BUTTON_HOME : 0) |
		(b & HBC_INPUT_UP ? WPAD_BUTTON_UP : 0) |
		(b & HBC_INPUT_DOWN ? WPAD_BUTTON_DOWN : 0) |
		(b & HBC_INPUT_LEFT ? WPAD_BUTTON_LEFT : 0) |
		(b & HBC_INPUT_RIGHT ? WPAD_BUTTON_RIGHT : 0) |
		(b & HBC_INPUT_PLUS ? WPAD_BUTTON_PLUS : 0) |
		(b & HBC_INPUT_MINUS ? WPAD_BUTTON_MINUS : 0) |
		(b & HBC_INPUT_1 ? WPAD_BUTTON_1 : 0) |
		(b & HBC_INPUT_2 ? WPAD_BUTTON_2 : 0);
}
#endif
