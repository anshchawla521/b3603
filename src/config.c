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

#include "config.h"
#include "eeprom.h"
#include "fixedpoint.h"

#include <string.h>

#define SYSTEM_CONFIG ((cfg_system_t *)0x4000)
#define OUTPUT_CONFIG ((cfg_output_t *)0x4040)

#define SYSTEM_CFG_VERSION 2
#define OUTPUT_CFG_VERSION 1

#define DEFAULT_NAME_STR "Unnamed"

cfg_system_t default_cfg_system = {
	.version = SYSTEM_CFG_VERSION,
	.name = "Unnamed",
	.default_on = 0,
	.output = 0,
	.autocommit = 1,

	.vin_adc = { .a = FLOAT_TO_FIXED(16*3.3/8.0), .b = 0 },
	/* Vout calibrated 2026-12-25 against a meter, two points. The owner
	 * reported three different numbers per point -- what was set, what the
	 * screen showed, and what the meter read -- which is two independent
	 * errors, so both paths are corrected separately.
	 *
	 *   set 2.00 V  -> screen 1.69 V  -> meter 1.535 V
	 *   set 20.00 V -> screen 19.66 V -> meter 19.180 V
	 *
	 * DISPLAY path. adc_to_volt() computes shown = adc*a - b. Back out the raw
	 * counts from the shown values using the OLD constants (379.1 and 3559.2),
	 * then solve a and b so those same counts read the meter values instead:
	 *   a: 5.650685 -> 5.548488   (was 1.8 % high)
	 *   b: 452 -> 568.3
	 *
	 * SET path. Independent of the display, because it is solved against the
	 * meter alone. The meter followed  meter = 0.980278*vset - 425.6 mV, so
	 * ask for a pre-distorted vset and fold that into pwm = vset*a + b:
	 *   a: 0.176970 -> 0.180530
	 *   b: 33 -> 109.8
	 * Both now predict 2000.0 mV and 20000.0 mV exactly at the two points.
	 *
	 * Current (cout_*) is UNCHANGED -- no ammeter readings were taken, so its
	 * coefficients are still the untested originals. */
	.vout_adc = { .a = FLOAT_TO_FIXED(5.548488), .b = FLOAT_TO_FIXED(568.3) },
	/* Current calibrated 2026-12-25, same two-point method, owner's readings:
	 *   set 499 mA -> screen 374 mA -> meter 354.4 mA
	 *   set 250 mA -> screen 126 mA -> meter 122.8 mA
	 *
	 * Unlike the voltage case the error here is dominated by OFFSET, not gain:
	 * halving the setpoint dropped the real current to 35 %, not 50 %. The fit
	 * is  meter = 0.930120*cset - 109.73 mA  -- a 110 mA offset -- which is why
	 * cout_pwm.b moves from 160 to 389 while a barely changes in proportion.
	 *
	 * Confidence check on the set-path model: at 499 mA the OLD coefficients
	 * give pwm = 1127.8, and the board itself reported "PWM CURRENT 1128".
	 *
	 * At CAP_CMAX (3000 mA) the new pwm is 6644 against TIM1_ARR = 16384, so
	 * there is no clipping at the top of the range. */
	.cout_adc = { .a = FLOAT_TO_FIXED(0.481527), .b = FLOAT_TO_FIXED(181.6) },
	.vout_pwm = { .a = FLOAT_TO_FIXED(0.180530), .b = FLOAT_TO_FIXED(109.8) },
	.cout_pwm = { .a = FLOAT_TO_FIXED(2.085100), .b = FLOAT_TO_FIXED(388.8) },
};

cfg_output_t default_cfg_output = {
	OUTPUT_CFG_VERSION,
	5000, // 5V
	500, // 0.5A
	0,
	0,
};

void config_default_system(cfg_system_t *sys)
{
	memcpy(sys, &default_cfg_system, sizeof(default_cfg_system));
}

inline void validate_system_config(cfg_system_t *sys)
{
	/* These tests were inverted. A non-zero calibration coefficient means the
	 * stored config IS good, but the old condition treated it as a reason to
	 * overwrite with defaults -- so any calibration was discarded on the next
	 * boot and could never persist. (It went unnoticed because EEPROM writes
	 * were silently failing anyway; see the eeprom.c precedence fix.) A zero
	 * coefficient is the real "uninitialised" signal. The name test is gone:
	 * a blank name is legitimate. */
	if (sys->version != SYSTEM_CFG_VERSION ||
			sys->vin_adc.a == 0 ||
			sys->vout_adc.a == 0 ||
			sys->cout_adc.a == 0 ||
			sys->vout_pwm.a == 0 ||
			sys->cout_pwm.a == 0
			)
	{ // if any paramter defined or version not equal then update 
		config_default_system(sys);
		// TODO: If we want easy upgradability we can implement it here to
		// upgrade from an old struct to a new one.
	}
}

void config_load_system(cfg_system_t *sys)
{
#if TEST
	memset(sys, 0, sizeof(*sys));
#else
	memcpy(sys, SYSTEM_CONFIG, sizeof(*sys));
#endif
	validate_system_config(sys);
}

void config_save_system(cfg_system_t *sys)
{
	eeprom_save_data((uint8_t*)SYSTEM_CONFIG, (uint8_t*)sys, sizeof(*sys));
}

void config_default_output(cfg_output_t *cfg)
{
	memcpy(cfg, &default_cfg_output, sizeof(default_cfg_output));
}

inline void validate_output_config(cfg_output_t *cfg)
{
	if (cfg->version != OUTPUT_CFG_VERSION || cfg->vset == 0 || cfg->cset == 0) {
		config_default_output(cfg);
	}
}

void config_load_output(cfg_output_t *cfg)
{
#if TEST
	memset(cfg, 0, sizeof(*cfg));
#else
	memcpy(cfg, OUTPUT_CONFIG, sizeof(*cfg));
#endif
	validate_output_config(cfg);
}

void config_save_output(cfg_output_t *cfg)
{
	eeprom_save_data((uint8_t*)OUTPUT_CONFIG, (uint8_t*)cfg, sizeof(*cfg));
}
