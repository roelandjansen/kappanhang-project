#include "freq_validation.h"
#include "log.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

//
// Plain Hz; 0 when it does not fit (a wrapped value would be another frequency)
//

static uint32_t parse_hz(const char *s) {
	errno = 0;
	unsigned long long hz = strtoull(s, NULL, 10);

	return (s[0] == '-' || errno != 0 || hz > UINT32_MAX) ? 0 : (uint32_t)hz;
}

//
// Parse frequency string (dot notation or plain Hz)
//
// Rules for dot notation:
//   Each dot separates a 3-digit group (MHz.kHz.Hz).
//   The last typed group is right-padded to 3 digits with zeros.
//   Missing trailing groups are filled with 000.
//
//   Examples:
//     "14200000"     → 14200000
//     "14.200.000"   → 14200000
//     "14."          → 14000000
//     "14.2"         → 14200000
//     "3.630"        → 3630000
//     "3.63"         → 3630000
//     "1.298.375.000"→ 1298375000  (IC-9700 23cm)
//
// Returns 0 on parse error.
//

uint32_t freq_parse(const char *s) {
	if (!s || !s[0]) return 0;

	// No dots: plain integer
	if (!strchr(s, '.'))
		return parse_hz(s);

	// Split on dots — max 4 fields (GHz.MHz.kHz.Hz for IC-9700 23cm)
	char tmp[24];
	strncpy(tmp, s, sizeof(tmp) - 1);
	tmp[sizeof(tmp) - 1] = '\0';

	char  *fields[5] = {0};
	int    nfields    = 0;
	char  *p          = tmp;
	char  *tok;

	while ((tok = strsep(&p, ".")) != NULL && nfields < 5)
		fields[nfields++] = tok;

	if (nfields < 2 || nfields > 4) return 0;

	// Build result: first field as-is, remaining fields right-padded to 3 digits
	char result[24] = {0};
	int  rlen       = 0;

	for (int i = 0; i < nfields; i++) {
		char *f    = fields[i];
		int   flen = (int)strlen(f);

		if (i == 0) {
			// Leading group: 1-3 digits
			if (flen == 0 || flen > 3) return 0;
			for (int j = 0; j < flen; j++) {
				if (f[j] < '0' || f[j] > '9') return 0;
				result[rlen++] = f[j];
			}
		} else {
			// Subsequent groups: right-pad to 3 digits
			if (flen > 3) return 0;
			for (int j = 0; j < flen; j++) {
				if (f[j] < '0' || f[j] > '9') return 0;
				result[rlen++] = f[j];
			}
			for (int j = flen; j < 3; j++)
				result[rlen++] = '0';
		}
	}

	// Pad missing trailing groups
	int min_groups = (nfields == 4) ? 3 : 2;
	int missing    = min_groups - (nfields - 1);
	for (int i = 0; i < missing; i++) {
		result[rlen++] = '0';
		result[rlen++] = '0';
		result[rlen++] = '0';
	}

	result[rlen] = '\0';
	return parse_hz(result);
}

//
// Validate frequency for IC-7610/7851/7760 (HF transceivers)
//

static int validate_hf(uint64_t freq_hz) {
	if (freq_hz < FREQ_HF_MIN_HZ || freq_hz > FREQ_HF_MAX_HZ) {
		log_error("frequency out of range: %llu Hz (valid: 0.030-60 MHz)", (unsigned long long)freq_hz);
		return -1;
	}
	return 0;
}

//
// Validate frequency for IC-7300
//

static int validate_7300(uint64_t freq_hz) {
	if (freq_hz < FREQ_HF_MIN_HZ || freq_hz > FREQ_7300_MAX_HZ) {
		log_error("frequency out of range: %llu Hz (valid: 0.030-74.8 MHz)", (unsigned long long)freq_hz);
		return -1;
	}
	return 0;
}

//
// Validate frequency for IC-7300 Mark II (extended range)
//

static int validate_7300mk2(uint64_t freq_hz) {
	if (freq_hz < FREQ_7300MK2_MIN_HZ || freq_hz > FREQ_7300MK2_MAX_HZ) {
		log_error("frequency out of range: %llu Hz (valid: 0.030-74.8 MHz)", (unsigned long long)freq_hz);
		return -1;
	}
	return 0;
}

//
// Validate frequency for IC-9700 (VHF/UHF/SHF)
//

static int validate_9700(uint64_t freq_hz) {
	// 2m band
	if (freq_hz >= FREQ_9700_2M_MIN_HZ && freq_hz <= FREQ_9700_2M_MAX_HZ)
		return 0;
	
	// 70cm band
	if (freq_hz >= FREQ_9700_70CM_MIN_HZ && freq_hz <= FREQ_9700_70CM_MAX_HZ)
		return 0;
	
	// 23cm band
	if (freq_hz >= FREQ_9700_23CM_MIN_HZ && freq_hz <= FREQ_9700_23CM_MAX_HZ)
		return 0;
	
	log_error("frequency out of range: %llu Hz (valid: 144-146/430-450/1240-1300 MHz)", (unsigned long long)freq_hz);
	return -1;
}

//
// Validate frequency for IC-705 (all-band portable)
//

static int validate_705(uint64_t freq_hz) {
	if (freq_hz < FREQ_705_MIN_HZ || freq_hz > FREQ_705_MAX_HZ) {
		log_error("frequency out of range: %llu Hz (valid: 0.030-470 MHz)", (unsigned long long)freq_hz);
		return -1;
	}
	return 0;
}

//
// Validate frequency for IC-905 (satellite transceiver)
//

static int validate_905(uint64_t freq_hz) {
	// HF through SHF (continuous 0.030 MHz - 6 GHz)
	if (freq_hz >= FREQ_905_HF_MIN_HZ && freq_hz <= FREQ_905_HF_MAX_HZ)
		return 0;
	
	// K-band (10-24 GHz)
	if (freq_hz >= FREQ_905_SHF_MIN_HZ && freq_hz <= FREQ_905_SHF_MAX_HZ)
		return 0;
	
	log_error("frequency out of range: %llu Hz (valid: 0.030 MHz-6 GHz or 10-24 GHz)", (unsigned long long)freq_hz);
	return -1;
}

//
// Validate frequency for specific radio model
//

int freq_validate(uint64_t freq_hz, radio_model_t model) {
	// Absolute sanity check (all models)
	if (freq_hz < FREQ_ABSOLUTE_MIN_HZ || freq_hz > FREQ_ABSOLUTE_MAX_HZ) {
		log_error("frequency completely out of range: %llu Hz (absolute limits: 30 kHz - 24 GHz)",
		          (unsigned long long)freq_hz);
		return -1;
	}
	
	// Model-specific validation
	switch (model) {
	case RADIO_MODEL_7610:
	case RADIO_MODEL_7851:
	case RADIO_MODEL_7760:
		return validate_hf(freq_hz);
	
	case RADIO_MODEL_7300:
		return validate_7300(freq_hz);
	
	case RADIO_MODEL_7300MK2:
		return validate_7300mk2(freq_hz);
	
	case RADIO_MODEL_9700:
		return validate_9700(freq_hz);
	
	case RADIO_MODEL_705:
		return validate_705(freq_hz);
	
	case RADIO_MODEL_905:
		return validate_905(freq_hz);
	
	case RADIO_MODEL_UNKNOWN:
	default:
		// Unknown model: use conservative HF range (safest assumption)
		log_debug("unknown radio model, using HF validation (0.030-60 MHz)");
		return validate_hf(freq_hz);
	}
}

//
// Get human-readable frequency range for model
//

const char* freq_get_range_description(radio_model_t model) {
	switch (model) {
	case RADIO_MODEL_7610:
		return "IC-7610: 0.030-60 MHz (HF/6m)";
	case RADIO_MODEL_7851:
		return "IC-7851: 0.030-60 MHz (HF/6m)";
	case RADIO_MODEL_7760:
		return "IC-7760: 0.030-60 MHz (HF/6m)";
	case RADIO_MODEL_7300:
		return "IC-7300: 0.030-74.8 MHz (HF/6m)";
	case RADIO_MODEL_7300MK2:
		return "IC-7300 Mark II: 0.030-74.8 MHz (HF/6m extended)";
	case RADIO_MODEL_9700:
		return "IC-9700: 144-146/430-450/1240-1300 MHz (2m/70cm/23cm)";
	case RADIO_MODEL_705:
		return "IC-705: 0.030-470 MHz (HF/6m/2m/70cm)";
	case RADIO_MODEL_905:
		return "IC-905: 0.030 MHz-6 GHz + 10-24 GHz (HF-SHF + K-band)";
	case RADIO_MODEL_UNKNOWN:
	default:
		return "Unknown model: 0.030-60 MHz (HF default)";
	}
}
