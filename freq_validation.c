#include "freq_validation.h"
#include "log.h"
#include <stdio.h>

//
// Validate frequency for IC-7610/7851/7760 (HF transceivers)
//

static int validate_hf(uint64_t freq_hz) {
	if (freq_hz < FREQ_HF_MIN_HZ || freq_hz > FREQ_HF_MAX_HZ) {
		log_error("frequency out of range: %llu Hz (valid: 0.030-60 MHz)", freq_hz);
		return -1;
	}
	return 0;
}

//
// Validate frequency for IC-7300
//

static int validate_7300(uint64_t freq_hz) {
	if (freq_hz < FREQ_HF_MIN_HZ || freq_hz > FREQ_7300_MAX_HZ) {
		log_error("frequency out of range: %llu Hz (valid: 0.030-74.8 MHz)", freq_hz);
		return -1;
	}
	return 0;
}

//
// Validate frequency for IC-7300 Mark II (extended range)
//

static int validate_7300mk2(uint64_t freq_hz) {
	if (freq_hz < FREQ_7300MK2_MIN_HZ || freq_hz > FREQ_7300MK2_MAX_HZ) {
		log_error("frequency out of range: %llu Hz (valid: 0.030-74.8 MHz)", freq_hz);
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
	
	log_error("frequency out of range: %llu Hz (valid: 144-146/430-450/1240-1300 MHz)", freq_hz);
	return -1;
}

//
// Validate frequency for IC-705 (all-band portable)
//

static int validate_705(uint64_t freq_hz) {
	if (freq_hz < FREQ_705_MIN_HZ || freq_hz > FREQ_705_MAX_HZ) {
		log_error("frequency out of range: %llu Hz (valid: 0.030-470 MHz)", freq_hz);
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
	
	log_error("frequency out of range: %llu Hz (valid: 0.030 MHz-6 GHz or 10-24 GHz)", freq_hz);
	return -1;
}

//
// Validate frequency for specific radio model
//

int freq_validate(uint64_t freq_hz, radio_model_t model) {
	// Absolute sanity check (all models)
	if (freq_hz < FREQ_ABSOLUTE_MIN_HZ || freq_hz > FREQ_ABSOLUTE_MAX_HZ) {
		log_error("frequency completely out of range: %llu Hz (absolute limits: 30 kHz - 24 GHz)",
		          freq_hz);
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
