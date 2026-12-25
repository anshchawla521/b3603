/* Copyright (C) 2015 Baruch Even
 *
 * This file is part of the B3603 alternative firmware.
 *
 *  B3603 alternative firmware is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  B3603 alternative firmware is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with B3603 alternative firmware.  If not, see <http://www.gnu.org/licenses/>.
 */

#define FW_VERSION "1.0.2"
#define MODEL "B3603"
// #define STM8S003
/* debug_enable gates TWO separate things, worth knowing before re-enabling:
 *
 *   1. main() skips "CFG_GCR |= 1", so the SWIM debug interface stays alive
 *      and stm8flash / OpenOCD can still reach the chip.
 *   2. The entire body of detect_button_press() is compiled out, so the
 *      buttons do nothing at all.
 *
 * Both follow from PD1 being physically shared between SWIM and button
 * line B: you can have the SWIM debugger or the buttons, never both.
 *
 * Left OFF here so the buttons work. UART logging on PD5/PD6 is completely
 * independent of SWIM and works either way, so a serial adapter is how to
 * debug a build with the buttons live.
 */
// #define debug_enable

#include "address_definitions.h"
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <ctype.h>

#include "display.h"
#include "fixedpoint.h"
#include "uart.h"
#include "eeprom.h"
#include "outputs.h"
#include "config.h"
#include "parse.h"
#include "adc.h"

#define CAP_VMIN 10	   // 10mV
#define CAP_VMAX 35000 // 35 V
#define CAP_VSTEP 10   // 10mV

#define CAP_CMIN 1	  // 1 mA
#define CAP_CMAX 3000 // 3 A
#define CAP_CSTEP 1	  // 1 mA

cfg_system_t cfg_system;
cfg_output_t cfg_output;
state_t state;

inline void iwatchdog_init(void)
{
	IWDG_KR = 0xCC; // Enable IWDG
					// The default values give us about 15msec between pings
}

inline void iwatchdog_tick(void)
{
	IWDG_KR = 0xAA; // Reset the counter
}

/* ---------------------------------------------------------------------
 * Millisecond time base
 *
 * TIM4 is configured in pwm_and_timer_init() to overflow every 1.000 ms.
 * This ISR is its only consumer; it just counts. The counter is 16-bit so
 * it wraps every 65.536 s -- every user below compares *differences*,
 * which stay correct across the wrap in unsigned arithmetic provided the
 * interval being measured is under 65 s.
 * ------------------------------------------------------------------ */
volatile uint16_t systick_ms;

void TIM4_UPD_OVF_IRQHandler(void) __interrupt(23)
{
	TIM4_SR &= ~(1 << 0); /* clear UIF, else the interrupt re-fires at once */
	systick_ms++;
}

/* systick_ms is 16-bit on an 8-bit CPU, so a plain read can tear if the
 * ISR lands between the two byte accesses. Mask interrupts across the
 * read. Call only from main context -- it unconditionally re-enables
 * interrupts on exit. */
static uint16_t systick_get(void)
{
	uint16_t t;
	__asm__("sim");
	t = systick_ms;
	__asm__("rim");
	return t;
}

/* Defined further down, declared here because read_state() calls
 * detect_button_press() before its definition. Without this the compiler
 * falls back to an implicit declaration (SDCC warning 112). */
void detect_button_press(void);
void handel_display(void);

void commit_output()
{
	output_commit(&cfg_output, &cfg_system, state.constant_current);
}

void set_name(uint8_t *name)
{
	uint8_t idx;

	for (idx = 0; name[idx] != 0; idx++)
	{
		if (!isprint(name[idx]))
			name[idx] = '.'; // Eliminate non-printable chars
	}

	memcpy(cfg_system.name, name, sizeof(cfg_system.name));
	cfg_system.name[sizeof(cfg_system.name) - 1] = 0; // null termination

	uart_write_str("SNAME: ");
	uart_write_str(cfg_system.name);
	uart_write_str("\r\n");
}

void autocommit(void)
{
	if (cfg_system.autocommit)
	{
		commit_output();
	}
	else
	{
		uart_write_str("AUTOCOMMIT OFF: CHANGE PENDING ON COMMIT\r\n");
	}
}

void set_output(uint8_t *s)
{
	if (s[1] != 0)
	{
		uart_write_str("OUTPUT takes either 0 for OFF or 1 for ON, received: \"");
		uart_write_str(s);
		uart_write_str("\"\r\n");
		return;
	}

	if (s[0] == '0')
	{
		cfg_system.output = 0;
		uart_write_str("OUTPUT: OFF\r\n");
	}
	else if (s[0] == '1')
	{
		cfg_system.output = 1;
		uart_write_str("OUTPUT: ON\r\n");
	}
	else
	{
		uart_write_str("OUTPUT takes either 0 for OFF or 1 for ON, received: \"");
		uart_write_str(s);
		uart_write_str("\"\r\n");
	}

	autocommit();
}

void set_voltage(uint8_t *s)
{
	fixed_t val;

	val = parse_millinum(s);
	if (val == 0xFFFF)
		return;

	if (val > CAP_VMAX)
	{
		uart_write_str("VOLTAGE VALUE TOO HIGH\r\n");
		return;
	}
	if (val < CAP_VMIN)
	{
		uart_write_str("VOLTAGE VALUE TOO LOW\r\n");
		return;
	}

	uart_write_str("VOLTAGE: SET ");
	uart_write_millivolt(val);
	uart_write_str("\r\n");
	cfg_output.vset = val;

	autocommit();
}

void set_current(uint8_t *s)
{
	fixed_t val;

	val = parse_millinum(s);
	if (val == 0xFFFF)
		return;

	if (val > CAP_CMAX)
	{
		uart_write_str("CURRENT VALUE TOO HIGH\r\n");
		return;
	}
	if (val < CAP_CMIN)
	{
		uart_write_str("CURRENT VALUE TOO LOW\r\n");
		return;
	}

	uart_write_str("CURRENT: SET ");
	uart_write_milliamp(val);
	uart_write_str("\r\n");
	cfg_output.cset = val;

	autocommit();
}

void set_autocommit(uint8_t *s)
{
	if (strcmp(s, "1") == 0 || strcmp(s, "YES") == 0)
	{
		cfg_system.autocommit = 1;
		uart_write_str("AUTOCOMMIT: YES\r\n");
	}
	else if (strcmp(s, "0") == 0 || strcmp(s, "NO") == 0)
	{
		cfg_system.autocommit = 0;
		uart_write_str("AUTOCOMMIT: NO\r\n");
	}
	else
	{
		uart_write_str("UNKNOWN AUTOCOMMIT ARG: ");
		uart_write_str(s);
		uart_write_str("\r\n");
	}
}

void write_str(const char *prefix, const char *val)
{
	uart_write_str(prefix);
	uart_write_str(val);
	uart_write_str("\r\n");
}

void write_onoff(const char *prefix, uint8_t on)
{
	write_str(prefix, on ? "ON" : "OFF");
}

void write_millivolt(const char *prefix, uint16_t mv)
{
	uart_write_str(prefix);
	uart_write_millivolt(mv);
	uart_write_str("\r\n");
}

void write_milliamp(const char *prefix, uint16_t ma)
{
	uart_write_str(prefix);
	uart_write_milliamp(ma);
	uart_write_str("\r\n");
}

void write_int(const char *prefix, uint16_t val)
{
	uart_write_str(prefix);
	uart_write_int(val);
	uart_write_str("\r\n");
}

uint32_t _parse_uint(uint8_t *s)
{
	uint32_t val = 0;

	for (; *s; s++)
	{
		uint8_t ch = *s;
		if (ch >= '0' && ch <= '9')
		{
			val = val * 10 + (ch - '0');
		}
		else
		{
			return 0xFFFFFFFF;
		}
	}

	return val;
}

void parse_uint(const char *name, uint32_t *pval, uint8_t *s)
{
	uint32_t val = _parse_uint(s);
	if (val == 0xFFFFFFFF)
	{
		uart_write_str("FAILED TO PARSE ");
		uart_write_str(s);
		uart_write_str(" FOR ");
		uart_write_str(name);
	}
	else
	{
		*pval = val;
		uart_write_str("CALIBRATION SET ");
		uart_write_str(name);
	}
	uart_write_str("\r\n");
}

void process_input()
{
	/*


	*/
	/* A terminal that ends lines with CRLF delivers the LF as a second, empty
	 * line. The old code ran that through the whole strcmp chain and fell out
	 * at "UNKNOWN COMMAND", so every command from a CRLF terminal (PuTTY, the
	 * Arduino monitor, most of them) drew a spurious error right after its
	 * real reply. Observed live: MODEL returned "MODEL: B3603 / DONE /
	 * UNKNOWN COMMAND / DONE".
	 *
	 * Guarding uart_read_len == 0 also stops the line below writing
	 * uart_read_buf[-1].
	 *
	 * Both counters MUST be cleared before returning early: the main loop
	 * calls process_input() for as long as read_newline is set, so returning
	 * with it still set would spin forever. */
	if (uart_read_len == 0)
	{
		read_newline = 0;
		return;
	}

	// Eliminate the CR/LF character
	uart_read_buf[uart_read_len - 1] = 0;

	if (uart_read_buf[0] == 0) /* the line carried nothing but a terminator */
	{
		uart_read_len = 0;
		read_newline = 0;
		return;
	}

	if (strcmp(uart_read_buf, "MODEL") == 0)
	{
		uart_write_str("MODEL: " MODEL "\r\n");
	}
	else if (strcmp(uart_read_buf, "VERSION") == 0)
	{
		uart_write_str("VERSION: " FW_VERSION "\r\n");
	}
	else if (strcmp(uart_read_buf, "SYSTEM") == 0)
	{
		uart_write_str("MODEL: " MODEL "\r\n"
					   "VERSION: " FW_VERSION "\r\n");

		write_str("NAME: ", cfg_system.name);
		write_onoff("ONSTARTUP: ", cfg_system.default_on);
		write_onoff("AUTOCOMMIT: ", cfg_system.autocommit);
	}
	else if (strcmp(uart_read_buf, "CALIBRATION") == 0)
	{
		uart_write_str("CALIBRATE VIN ADC: ");
		uart_write_fixed_point(cfg_system.vin_adc.a);
		uart_write_ch('/');
		uart_write_fixed_point(cfg_system.vin_adc.b);
		uart_write_str("\r\n");
		uart_write_str("CALIBRATE VOUT ADC: ");
		uart_write_fixed_point(cfg_system.vout_adc.a);
		uart_write_ch('/');
		uart_write_fixed_point(cfg_system.vout_adc.b);
		uart_write_str("\r\n");
		uart_write_str("CALIBRATE COUT ADC: ");
		uart_write_fixed_point(cfg_system.cout_adc.a);
		uart_write_ch('/');
		uart_write_fixed_point(cfg_system.cout_adc.b);
		uart_write_str("\r\n");
		uart_write_str("CALIBRATE VOUT PWM: ");
		uart_write_fixed_point(cfg_system.vout_pwm.a);
		uart_write_ch('/');
		uart_write_fixed_point(cfg_system.vout_pwm.b);
		uart_write_str("\r\n");
		uart_write_str("CALIBRATE COUT PWM: ");
		uart_write_fixed_point(cfg_system.cout_pwm.a);
		uart_write_ch('/');
		uart_write_fixed_point(cfg_system.cout_pwm.b);
		uart_write_str("\r\n");
	}
	else if (strcmp(uart_read_buf, "RCALIBRATION") == 0)
	{
		uart_write_str("CALIBRATE VIN ADC: ");
		uart_write_int32(cfg_system.vin_adc.a);
		uart_write_ch('/');
		uart_write_int32(cfg_system.vin_adc.b);
		uart_write_str("\r\n");
		uart_write_str("CALIBRATE VOUT ADC: ");
		uart_write_int32(cfg_system.vout_adc.a);
		uart_write_ch('/');
		uart_write_int32(cfg_system.vout_adc.b);
		uart_write_str("\r\n");
		uart_write_str("CALIBRATE COUT ADC: ");
		uart_write_int32(cfg_system.cout_adc.a);
		uart_write_ch('/');
		uart_write_int32(cfg_system.cout_adc.b);
		uart_write_str("\r\n");
		uart_write_str("CALIBRATE VOUT PWM: ");
		uart_write_int32(cfg_system.vout_pwm.a);
		uart_write_ch('/');
		uart_write_int32(cfg_system.vout_pwm.b);
		uart_write_str("\r\n");
		uart_write_str("CALIBRATE COUT PWM: ");
		uart_write_int32(cfg_system.cout_pwm.a);
		uart_write_ch('/');
		uart_write_int32(cfg_system.cout_pwm.b);
		uart_write_str("\r\n"); /* was a bare '\r', so this ran into the DONE */
	}
	else if (strcmp(uart_read_buf, "LIMITS") == 0)
	{
		uart_write_str("LIMITS:\r\n");
		write_millivolt("VMIN: ", CAP_VMIN);
		write_millivolt("VMAX: ", CAP_VMAX);
		write_millivolt("VSTEP: ", CAP_VSTEP);
		write_milliamp("CMIN: ", CAP_CMIN);
		write_milliamp("CMAX: ", CAP_CMAX);
		write_milliamp("CSTEP: ", CAP_CSTEP);
	}
	else if (strcmp(uart_read_buf, "CONFIG") == 0)
	{
		uart_write_str("CONFIG:\r\n");
		write_onoff("OUTPUT: ", cfg_system.output);
		write_millivolt("VSET: ", cfg_output.vset);
		write_milliamp("CSET: ", cfg_output.cset);
		write_millivolt("VSHUTDOWN: ", cfg_output.vshutdown);
		write_millivolt("CSHUTDOWN: ", cfg_output.cshutdown);
	}
	else if (strcmp(uart_read_buf, "STATUS") == 0)
	{
		uart_write_str("STATUS:\r\n");
		write_onoff("OUTPUT: ", cfg_system.output);
		write_millivolt("VIN: ", state.vin);
		write_millivolt("VOUT: ", state.vout);
		write_milliamp("COUT: ", state.cout);
		write_str("CONSTANT: ", state.constant_current ? "CURRENT" : "VOLTAGE");
	}
	else if (strcmp(uart_read_buf, "RSTATUS") == 0)
	{
		uart_write_str("RSTATUS:\r\n");
		write_onoff("OUTPUT: ", cfg_system.output);
		write_int("VIN ADC: ", state.vin_raw);
		write_millivolt("VIN: ", state.vin);
		write_int("VOUT ADC: ", state.vout_raw);
		write_millivolt("VOUT: ", state.vout);
		write_int("COUT ADC: ", state.cout_raw);
		write_milliamp("COUT: ", state.cout);
		write_str("CONSTANT: ", state.constant_current ? "CURRENT" : "VOLTAGE");
	}
	else if (strcmp(uart_read_buf, "COMMIT") == 0)
	{
		commit_output();
	}
	else if (strcmp(uart_read_buf, "SAVE") == 0)
	{
		config_save_system(&cfg_system);
		config_save_output(&cfg_output);
		uart_write_str("SAVED\r\n");
	}
	else if (strcmp(uart_read_buf, "LOAD") == 0)
	{
		config_load_system(&cfg_system);
		config_load_output(&cfg_output);
		autocommit();
	}
	else if (strcmp(uart_read_buf, "RESTORE") == 0)
	{
		config_default_system(&cfg_system);
		config_default_output(&cfg_output);
		autocommit();
#if DEBUG
	}
	else if (strcmp(uart_read_buf, "STUCK") == 0)
	{
		// Allows debugging of the IWDG feature
		uart_write_str("STUCK\r\n");
		uart_write_flush();
		while (1)
			; // Induce watchdog reset
#endif
	}
	else
	{
		// Process commands with arguments
		uint8_t idx;
		uint8_t space_found = 0;

		for (idx = 0; idx < uart_read_len; idx++)
		{
			if (uart_read_buf[idx] == ' ')
			{
				uart_read_buf[idx] = 0;
				space_found = 1;
				break;
			}
		}

		if (space_found)
		{
			if (strcmp(uart_read_buf, "SNAME") == 0)
			{
				set_name(uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "OUTPUT") == 0)
			{
				set_output(uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "VOLTAGE") == 0)
			{
				set_voltage(uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "CURRENT") == 0)
			{
				set_current(uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "AUTOCOMMIT") == 0)
			{
				set_autocommit(uart_read_buf + idx + 1);
				/*			} else if (strcmp(uart_read_buf, "CALVIN1") == 0) {
								calibrate_vin(1, parse_millinum(uart_read_buf+idx+1), state.vin_raw, &cfg_system.vin_adc);
							} else if (strcmp(uart_read_buf, "CALVIN2") == 0) {
								calibrate_vin(2, parse_millinum(uart_read_buf+idx+1), state.vin_raw, &cfg_system.vin_adc);
							} else if (strcmp(uart_read_buf, "CALVOUT1") == 0) {
								calibrate_vout(1, parse_millinum(uart_read_buf+idx+1), state.vout_raw, &cfg_system.vout_adc, &cfg_system.vout_pwm);
							} else if (strcmp(uart_read_buf, "CALVOUT2") == 0) {
								calibrate_vout(2, parse_millinum(uart_read_buf+idx+1), state.vout_raw, &cfg_system.vout_adc, &cfg_system.vout_pwm);
							} else if (strcmp(uart_read_buf, "CALCOUT1") == 0) {
								calibrate_cout(1, parse_millinum(uart_read_buf+idx+1), state.cout_raw, &cfg_system.cout_adc, &cfg_system.cout_pwm);
							} else if (strcmp(uart_read_buf, "CALCOUT2") == 0) {
								calibrate_cout(2, parse_millinum(uart_read_buf+idx+1), state.cout_raw, &cfg_system.cout_adc, &cfg_system.cout_pwm); */
			}
			else if (strcmp(uart_read_buf, "CALVOUTADCA") == 0)
			{
				parse_uint("ADC VOUT A", &cfg_system.vout_adc.a, uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "CALVOUTADCB") == 0)
			{
				parse_uint("ADC VOUT B", &cfg_system.vout_adc.b, uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "CALVOUTPWMA") == 0)
			{
				parse_uint("PWM VOUT A", &cfg_system.vout_pwm.a, uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "CALVOUTPWMB") == 0)
			{
				parse_uint("PWM VOUT B", &cfg_system.vout_pwm.b, uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "CALCOUTADCA") == 0)
			{
				parse_uint("ADC COUT A", &cfg_system.cout_adc.a, uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "CALCOUTADCB") == 0)
			{
				parse_uint("ADC COUT B", &cfg_system.cout_adc.b, uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "CALCOUTPWMA") == 0)
			{
				parse_uint("PWM COUT A", &cfg_system.cout_pwm.a, uart_read_buf + idx + 1);
			}
			else if (strcmp(uart_read_buf, "CALCOUTPWMB") == 0)
			{
				parse_uint("PWM COUT B", &cfg_system.cout_pwm.b, uart_read_buf + idx + 1);
			}
			else
			{
				uart_write_str("UNKNOWN COMMAND!\r\n");
			}
		}
		else
		{
			uart_write_str("UNKNOWN COMMAND\r\n");
		}
	}
	uart_write_str("DONE\r\n");

	uart_read_len = 0;
	read_newline = 0;
}

inline void clk_init()
{
	CLK_CKDIVR = 0x00; // Set the frequency to 16 MHz
}

inline void pinout_init()
{
	// PA1 is 74HC595 SHCP, output
	// PA2 is 74HC595 STCP, output
	// PA3 is CV/CC leds, output (& input to disable)
	PA_ODR = 0;
	PA_DDR = (1 << 1) | (1 << 2);
	/* Bit 3 deliberately NOT set: PA3 starts as an input and a pull-up there
	 * weakly lights the CC LED. cvcc_led_cc()/cv() set it when PA3 becomes an
	 * output; cvcc_led_off() clears it again. */
	PA_CR1 = (1 << 1) | (1 << 2);
	/* PA3 is left as an INPUT to switch the CV/CC LED off (outputs.c:95).
	 * For an INPUT pin CR2 is NOT slope control -- it is the EXTERNAL
	 * INTERRUPT ENABLE. Setting bit 3 here therefore armed the Port A
	 * interrupt (IRQ3, vector 0x8014). That vector holds 82 00 00 00,
	 * a JPF to 0x000000, so the first interrupt after rim jumped into
	 * RAM and, with nothing to clear the flag, re-fired until the stack
	 * was consumed. Harmless while interrupts were globally masked;
	 * fatal once TIM4 required rim. Bit 3 is cleared below.
	 * PA1/PA2 stay set: they are OUTPUTS, where CR2 means fast slope. */
	PA_CR2 = (1 << 1) | (1 << 2); // PA1,PA2 outputs: fast slope. PA3: no interrupt

	// PB4 is Enable control, output
	// PB5 is CV/CC sense, input
	PB_ODR = (1 << 4); // For safety we start with off-state
	PB_DDR = (1 << 4);
	PB_CR1 = (1 << 4);
	PB_CR2 = 0;

	// PC3 is unknown, input
	// PC4 is Iout sense, input adc, AIN2
	// PC5 is Vout control, output
	// PC6 is Iout control, output
	// PC7 is Button 1, input
	PC_ODR = 0;
	PC_DDR = (1 << 5) | (1 << 6) | (1 << 3);
	PC_CR1 = (1 << 7) | (1 << 3); // For the button // set push pull
	PC_CR2 = (1 << 5) | (1 << 6);

	// PD1 is Button 2, input
	// PD2 is Vout sense, input adc, AIN3
	// PD3 is Vin sense, input adc, AIN4
	// PD4 is 74HC595 DS, output
	// PD5 is UART1_TX, output push-pull
	// PD6 is UART1_RX, input with pull-up
	/* PD5 MUST be an output for UART1_TX to drive the line. Verified on
	 * hardware: with PD_DDR bit 5 clear, PD_IDR bit 5 read 0 while the
	 * USART reported TXE+TC set -- the peripheral had "sent" the bytes
	 * but the pin was still a floating input, so nothing reached the
	 * wire. Setting bit 5 made PD_IDR bit 5 read 1, the UART idle mark.
	 * This is why the board had never produced any serial output.
	 * CR1 bit 5 = push-pull (PD5 is an output); CR1 bit 6 = pull-up on
	 * PD6 (PD6 is an input), so a disconnected RX idles high instead of
	 * floating low and framing endless 0x00 bytes.
	 * CR2 bit 6 is deliberately left clear: for an INPUT pin CR2 is the
	 * external-interrupt enable, the same trap that PA3 fell into. */
	PD_DDR = (1 << 4) | (1 << 5);
	PD_CR1 = (1 << 1) | (1 << 4) | (1 << 5) | (1 << 6); // button, 595 DS, TX pp, RX pu
	PD_CR2 = (1 << 4);
}

void config_load(void)
{
	config_load_system(&cfg_system);
	config_load_output(&cfg_output);

	if (cfg_system.default_on)
		cfg_system.output = 1;
	else
		cfg_system.output = 0;

	// state.pc3 = 1;
}

void read_state(void)
{
	uint8_t tmp;
	/* The scan in detect_button_press() reconfigures PC7/PD1 between
	 * input and output and relies on hand-tuned settling time, so a 1 ms
	 * tick landing in the middle of it would skew the readings. Mask
	 * interrupts across the whole scan. Done here rather than inside the
	 * function because that function has several early returns. */
	__asm__("sim");
	detect_button_press();
	__asm__("rim");
	// tmp = (PC_IDR & (1 << 3)) ? 1 : 0;
	// if (state.pc3 != tmp)
	// {
	// 	uart_write_str("PC3 is now ");
	// 	uart_write_ch('0' + tmp);
	// 	uart_write_str("\r\n");
	// 	state.pc3 = tmp;
	// }

	tmp = (PB_IDR & (1 << 5)) ? 1 : 0;
	if (state.constant_current != tmp)
	{
		state.constant_current = tmp;
		output_check_state(&cfg_system, state.constant_current);
	}

	if (adc_ready())
	{
		uint16_t val = adc_read();
		uint8_t ch = adc_channel();

		switch (ch)
		{
		case 2:
			state.cout_raw = val;
			// Calculation: val * cal_cout_a * 3.3 / 1024 - cal_cout_b
			state.cout = adc_to_volt(val, &cfg_system.cout_adc);
			ch = 3;
			break;
		case 3:
			state.vout_raw = val;
			// Calculation: val * cal_vout_a * 3.3 / 1024 - cal_vout_b
			state.vout = adc_to_volt(val, &cfg_system.vout_adc);
			ch = 4;
			break;
		case 4:
			state.vin_raw = val;
			// Calculation: val * cal_vin * 3.3 / 1024
			state.vin = adc_to_volt(val, &cfg_system.vin_adc);
			ch = 2;
			break;
		}

		adc_start(ch);
	}
}

void ensure_afr0_set(void)
{
	if ((OPT2 & 1) == 0)
	{
		while (1)
		{
			display_show('0' + 12, 0, '0', 0, '0', 0, '0', 0);
			display_refresh();
		}
		uart_flush_writes();
		if (eeprom_set_afr0())
		{
			uart_write_str("AFR0 set, reseting the unit\r\n");
			uart_flush_writes();
			iwatchdog_init();
			while (1)
				; // Force a reset in a few msec
		}
		else
		{
			uart_write_str("AFR0 not set and programming failed!\r\n");
		}
	}
}

/* Give a button line time to settle before sampling it. The author found
 * with a scope that port C's edge is far slower than port D's -- there is
 * RC on these lines -- and worked around it in the UP phase with a
 * repeated register write. The OK phase had no such wait, so PC7 was
 * sampled while still high and OK was missed on most passes. volatile
 * keeps the optimiser from deleting the loop. ~200 iterations is on the
 * order of 100 us at 16 MHz, negligible against a sub-millisecond scan. */
static void btn_settle(void)
{
	volatile uint8_t d = 200;
	while (d--)
		;
}

void detect_button_press()
{
#ifndef debug_enable
	state.button_status = state.button_status << 4;
	// opt2 afr0 sets c7 as tim1 ch2
	// configure both as input for safety
	// no debounce protection
	// ideally make output high first then input pull up

	// PC_ODR |= 1 << 3;	// for creating marker on scope using pc3
	PC_CR1 |= (1 << 7); // enable pull up on pc7 / push pull
	PD_CR1 |= (1 << 1);
	PD_DDR &= ~(1 << 1); // making pin as input
	PC_DDR &= ~(1 << 7);

	PC_ODR &= ~(1 << 7); // default output 0
	PD_ODR &= ~(1 << 1);

	if ((PD_IDR & (1 << 1)) == 0)
	{
		// down button press
		state.button_status |= 1 << 1;
		return;
	}

	if ((PC_IDR & (1 << 7)) == 0)
	{
		// set button press
		state.button_status |= 1 << 0;
		return;
	}

	PD_ODR &= (~(1 << 1)); // make pd1 go low push pull
	PD_DDR |= 1 << 1;
	btn_settle(); // let PC7 be pulled down through the OK button first
	if ((PC_IDR & (1 << 7)) == 0)
	{
		// ok button press
		state.button_status |= 1 << 3;
		PC_CR1 |= (1 << 7); // enable pull up on pc7
		PD_CR1 |= (1 << 1);
		PD_DDR &= ~(1 << 1); // make input
		PC_DDR &= ~(1 << 7);
		return;
	}

	PD_ODR |= (1 << 1);	 // be careful
	PD_DDR &= ~(1 << 1); // make input
	PC_DDR |= 1 << 7;
	PC_DDR |= 1 << 7; // repeated so as to waste time and give pc7 time to fall since from oscilloscope i infered that everthing was correct just that the fall time of port c was much greater than port d so just created a delay so that pc7 could fall more

	if ((PD_IDR & (1 << 1)) == 0)
	{
		// up button press
		state.button_status |= 1 << 2;
		PC_CR1 |= (1 << 7); // enable pull up on pc7
		PD_CR1 |= (1 << 1);
		PD_DDR &= ~(1 << 1); // make input
		PC_DDR &= ~(1 << 7);
		return;
	}

	PC_ODR |= (1 << 7); // make pc7 go high for faster rise
	PC_CR1 |= (1 << 7); // enable pull up on pc7
	PD_CR1 |= (1 << 1);
	PD_DDR &= ~(1 << 1); // make input
	PC_DDR &= ~(1 << 7);
// PC_ODR &= ~(1 << 3); // for creating marker on scope
#endif
}

/* ---------------------------------------------------------------------
 * Front panel UI
 *
 * Behaviour follows the original B3603 user manual (Elecrow, "B3603 DC-DC
 * Digital Control Step-down Module User Manual"):
 *
 *   Output OFF (standby)
 *     SET    - if a setpoint was just changed, save it and show "----";
 *              otherwise toggle between the voltage and current setpoint
 *     OK     - turn the output on
 *     UP/DN  - adjust the setpoint currently on the display
 *
 *   Output ON
 *     SET    - turn the output off
 *     OK     - cycle the displayed parameter
 *     UP/DN  - adjust the parameter currently on the display
 *
 *   UP/DOWN in both states: a short press moves one step ("short press the
 *   button can accurate regulation" in the manual), holding auto-repeats
 *   ("long press the button can quickly regulate"), and holding longer
 *   still multiplies the step by 10.
 *
 * Step sizes are the manual's stated resolution, 0.01 V and 0.001 A,
 * which are already defined as CAP_VSTEP (10 mV) and CAP_CSTEP (1 mA).
 * ------------------------------------------------------------------ */

/* Bit positions in the low nibble of state.button_status, as set by
 * detect_button_press(). The high nibble holds the previous scan. */
#define BTN_SET  (1 << 0)
#define BTN_DOWN (1 << 1)
#define BTN_UP   (1 << 2)
#define BTN_OK   (1 << 3)

#define BTN_HITS            3    /* sightings needed before a press latches */
#define BTN_RELEASE_MS      40   /* lines must be quiet this long to release */
#define BTN_REPEAT_DELAY_MS 400  /* hold this long before auto-repeat starts */
#define BTN_REPEAT_MS       40   /* auto-repeat interval: 25 steps/second */
#define BTN_ACCEL_MS        1500 /* hold this long and each step becomes x10 */
#define UI_SAVED_SHOW_MS    700  /* how long "----" stays on the display */

/* Parameter shown while the output is ON; OK cycles through these. */
#define UI_SHOW_VOLT  0
#define UI_SHOW_CURR  1
#define UI_SHOW_COUNT 2

/* Which setpoint UP/DOWN act on. */
#define UI_TGT_VOLT 0
#define UI_TGT_CURR 1

static uint8_t ui_edit_current; /* standby: 0 = voltage, 1 = current */
static uint8_t ui_show;         /* output on: UI_SHOW_* */
static uint8_t ui_dirty;        /* setpoint changed since the last SET */
static uint8_t btn_debounced;   /* last accepted button bitmask */
static uint8_t btn_cand;        /* code currently accumulating sightings */
static uint8_t btn_cand_hits;   /* how many times btn_cand has been seen */
static uint16_t btn_quiet_ms;   /* when the lines were last seen active */
static uint16_t btn_press_ms;   /* when the current UP/DOWN press began */
static uint16_t btn_repeat_ms;  /* when the next auto-repeat is due */
static uint16_t ui_saved_ms;    /* when "----" went up; 0 = not showing */

/* Debounce the raw scan and return only the buttons that have just become
 * pressed on this call (rising edges). */
static uint8_t buttons_update(uint16_t now)
{
	uint8_t raw = state.button_status & 0x0F;
	uint8_t edges;

	/* The original "raw must be unchanged for 25 ms" rule assumed the scan
	 * reports a held button on every pass. It does not: OK is read from PC7
	 * immediately after PD1 is driven low, and PC7 falls far more slowly than
	 * PD1 (the same asymmetry the author found with a scope for UP), so OK is
	 * seen only on some passes. Any miss reset the 25 ms window, which is why
	 * OK needed holding for seconds before it latched.
	 *
	 * Count sightings instead: a code latches once seen BTN_HITS times, misses
	 * in between do not matter, and release is declared only after the lines
	 * have been quiet for BTN_RELEASE_MS. */
	edges = 0;

	if (raw != 0)
	{
		if (raw == btn_cand)
		{
			if (btn_cand_hits < 0xFF)
				btn_cand_hits++;
		}
		else
		{
			btn_cand = raw;
			btn_cand_hits = 1;
		}
		btn_quiet_ms = now;
	}
	else if ((uint16_t)(now - btn_quiet_ms) >= BTN_RELEASE_MS)
	{
		btn_cand = 0;
		btn_cand_hits = 0;
		btn_debounced = 0;
	}

	if (btn_cand_hits >= BTN_HITS && btn_cand != btn_debounced)
	{
		edges = btn_cand & ~btn_debounced;
		btn_debounced = btn_cand;
	}
	return edges;
}

/* Which setpoint do UP/DOWN act on right now? */
static uint8_t ui_target(void)
{
	if (!cfg_system.output)
		return ui_edit_current ? UI_TGT_CURR : UI_TGT_VOLT;
	return (ui_show == UI_SHOW_CURR) ? UI_TGT_CURR : UI_TGT_VOLT;
}

/* Move a setpoint by mult steps, clamped to the CAP_* limits. */
static void ui_adjust(uint8_t target, uint8_t up, uint16_t mult)
{
	if (target == UI_TGT_CURR)
	{
		uint16_t step = (uint16_t)(CAP_CSTEP * mult);
		if (up)
		{
			if (cfg_output.cset > (uint16_t)(CAP_CMAX - step))
				cfg_output.cset = CAP_CMAX;
			else
				cfg_output.cset += step;
		}
		else
		{
			if (cfg_output.cset < (uint16_t)(CAP_CMIN + step))
				cfg_output.cset = CAP_CMIN;
			else
				cfg_output.cset -= step;
		}
	}
	else
	{
		uint16_t step = (uint16_t)(CAP_VSTEP * mult);
		if (up)
		{
			if (cfg_output.vset > (uint16_t)(CAP_VMAX - step))
				cfg_output.vset = CAP_VMAX;
			else
				cfg_output.vset += step;
		}
		else
		{
			if (cfg_output.vset < (uint16_t)(CAP_VMIN + step))
				cfg_output.vset = CAP_VMIN;
			else
				cfg_output.vset -= step;
		}
	}

	ui_dirty = 1;
	if (cfg_system.output)
		commit_output(); /* follow the new setpoint immediately */
}

/* Render a milli-unit value: amps == 0 gives "00.00" from millivolts,
 * amps == 1 gives "0.000" from milliamps. */
static void ui_show_value(uint16_t milli, uint8_t amps)
{
	if (amps)
		display_show('0' + (milli / 1000) % 10, 1,
					 '0' + (milli / 100) % 10, 0,
					 '0' + (milli / 10) % 10, 0,
					 '0' + milli % 10, 0);
	else
		display_show('0' + (milli / 10000) % 10, 0,
					 '0' + (milli / 1000) % 10, 1,
					 '0' + (milli / 100) % 10, 0,
					 '0' + (milli / 10) % 10, 0);
}

void handel_display(void)
{
	uint16_t now = systick_get();
	uint8_t edges = buttons_update(now);
	uint8_t held = btn_debounced;

	/* ---- SET ---- */
	if (edges & BTN_SET)
	{
		if (cfg_system.output)
		{
			/* With OK now the on/off switch, SET cycles which measurement is
			 * shown while the output is live. It no longer closes the output:
			 * that would make two keys do the same job and reinstate the
			 * accidental-shutdown hazard OK was moved to avoid. */
			ui_show++;
			if (ui_show >= UI_SHOW_COUNT)
				ui_show = UI_SHOW_VOLT;
			uart_write_str("BTN SET: DISPLAY\r\n");
		}
		else if (ui_dirty)
		{
			/* Manual, step 2: a changed value is saved and "----" shown. */
			ui_dirty = 0;
			ui_saved_ms = now | 1; /* never 0 -- that means "not showing" */
			config_save_output(&cfg_output);
			uart_write_str("BTN SET: SAVED\r\n");
		}
		else
		{
			ui_edit_current = !ui_edit_current;
			uart_write_str("BTN SET: SWITCH\r\n");
		}
	}

	/* ---- OK ---- */
	if (edges & BTN_OK)
	{
		/* Owner's request, and a deliberate change from the manual: a single
		 * press of OK toggles the output both ways. The manual has OK turn the
		 * output on and SET turn it off, which is the asymmetry behind the
		 * EEVblog "how the SET key could be fatal" thread. Cycling the
		 * displayed parameter moves to SET (below) now that OK is the switch. */
		cfg_system.output = !cfg_system.output;
		commit_output();
		uart_write_str(cfg_system.output ? "BTN OK: OUTPUT ON\r\n"
		                                 : "BTN OK: OUTPUT OFF\r\n");
	}

	/* ---- UP / DOWN, with auto-repeat ---- */
	if (edges & (BTN_UP | BTN_DOWN))
	{
		btn_press_ms = now;
		btn_repeat_ms = now + BTN_REPEAT_DELAY_MS;
		ui_adjust(ui_target(), (edges & BTN_UP) ? 1 : 0, 1);
	}
	else if (held & (BTN_UP | BTN_DOWN))
	{
		/* Cast to signed so the comparison survives the 16-bit wrap. */
		if ((int16_t)(now - btn_repeat_ms) >= 0)
		{
			uint16_t mult = ((uint16_t)(now - btn_press_ms) >= BTN_ACCEL_MS) ? 10 : 1;
			btn_repeat_ms = now + BTN_REPEAT_MS;
			ui_adjust(ui_target(), (held & BTN_UP) ? 1 : 0, mult);
		}
	}

	/* ---- what goes on the display ---- */
	if (ui_saved_ms)
	{
		if ((uint16_t)(now - ui_saved_ms) < UI_SAVED_SHOW_MS)
		{
			display_show(DISP_DASH, 0, DISP_DASH, 0, DISP_DASH, 0, DISP_DASH, 0);
			return;
		}
		ui_saved_ms = 0;
	}

	if (!cfg_system.output)
	{
		/* Standby shows the setpoint being edited. */
		if (ui_edit_current)
			ui_show_value(cfg_output.cset, 1);
		else
			ui_show_value(cfg_output.vset, 0);
	}
	else
	{
		/* Running shows the measured output. */
		if (ui_show == UI_SHOW_CURR)
			ui_show_value(state.cout, 1);
		else
			ui_show_value(state.vout, 0);
	}
}
void main()
{
	unsigned long i = 0;
#ifndef debug_enable
	CFG_GCR |= 1; // to disable SWIM and enable general IO operation
#endif

	pinout_init();

	clk_init();
	uart_init();
	pwm_and_timer_init();
	adc_init();

	config_load();

	uart_write_str("\r\n" MODEL " starting: Version " FW_VERSION "\r\n");

	ensure_afr0_set();

	/* Globals are initialised; let the TIM4 1 ms tick start arriving. */
	__asm__("rim");

	iwatchdog_init();
	adc_start(4);
	commit_output();

	do
	{
		iwatchdog_tick();
		read_state();
		handel_display();
		display_refresh();
		uart_drive();

		if (read_newline)
		{
			process_input();
		}
	} while (1);
}
