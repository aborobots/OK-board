#pragma once
/* First app startup action: shut down GPIO38 CTRL before configuring I2S.
 * ROM/BOOT safety still requires the external R9 pull-down. */
void wb_audio_prepare_gpio(void);
int wb_audio_last_error(void);
