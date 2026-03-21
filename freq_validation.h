#ifndef KAPPANHANG_FREQ_VALIDATION_H
#define KAPPANHANG_FREQ_VALIDATION_H

#include <stdint.h>
#include <stdbool.h>

//
// Frequency validation - model-aware bounds checking
//
// ICOM transceiver frequency coverage (from official specs):
//
// IC-7610:  0.030 - 60 MHz (HF/6m, RX: 0.030-74.8 MHz)
// IC-7851:  0.030 - 60 MHz (HF/6m, RX: 0.030-75 MHz)
// IC-7760:  0.030 - 60 MHz (HF/6m, RX: 0.030-75 MHz)
// IC-7300:  0.030 - 74.8 MHz (HF/6m + some VHF RX)
// IC-9700:  144-146/430-450/1240-1300 MHz (2m/70cm/23cm)
// IC-705:   0.030 - 470 MHz (HF/6m/2m/70cm, RX: 0.030-470 + FM broadcast/airband)
// IC-905:   0.030 MHz - 6 GHz + 10-24 GHz (HF through SHF, satellite)
//
// Note: These ranges are for TX. RX ranges are wider but not validated here
// since kappanhang controls TX operations.
//

//
// Absolute frequency limits (hardware maximum across all models)
//

#define FREQ_ABSOLUTE_MIN_HZ           30000ULL     // 30 kHz (IC-705/7610/7851 lower limit)
#define FREQ_ABSOLUTE_MAX_HZ    24000000000ULL     // 24 GHz (IC-905 upper limit)

//
// Model-specific frequency ranges (TX coverage)
//

// HF transceivers (IC-7610, IC-7851, IC-7760, IC-7300)
#define FREQ_HF_MIN_HZ              30000ULL       // 30 kHz
#define FREQ_HF_MAX_HZ           60000000ULL       // 60 MHz

// IC-7300 extended (has some VHF RX)
#define FREQ_7300_MAX_HZ         74800000ULL       // 74.8 MHz

// IC-7300 Mark II (extended TX range)
#define FREQ_7300MK2_MIN_HZ         30000ULL       // 30 kHz
#define FREQ_7300MK2_MAX_HZ      74800000ULL       // 74.8 MHz

// IC-9700 (VHF/UHF/SHF)
#define FREQ_9700_2M_MIN_HZ     144000000ULL       // 144 MHz (2m)
#define FREQ_9700_2M_MAX_HZ     146000000ULL       // 146 MHz
#define FREQ_9700_70CM_MIN_HZ   430000000ULL       // 430 MHz (70cm)
#define FREQ_9700_70CM_MAX_HZ   450000000ULL       // 450 MHz
#define FREQ_9700_23CM_MIN_HZ  1240000000ULL       // 1240 MHz (23cm)
#define FREQ_9700_23CM_MAX_HZ  1300000000ULL       // 1300 MHz

// IC-705 (all-band portable)
#define FREQ_705_MIN_HZ             30000ULL       // 30 kHz
#define FREQ_705_MAX_HZ         470000000ULL       // 470 MHz

// IC-905 (satellite transceiver with SHF)
#define FREQ_905_HF_MIN_HZ          30000ULL       // 30 kHz
#define FREQ_905_HF_MAX_HZ     6000000000ULL       // 6 GHz (VHF/UHF/SHF)
#define FREQ_905_SHF_MIN_HZ  10000000000ULL        // 10 GHz (K-band)
#define FREQ_905_SHF_MAX_HZ  24000000000ULL        // 24 GHz (K-band upper)

//
// Model identifiers (matches args_radio_model and detection)
//

typedef enum {
	RADIO_MODEL_UNKNOWN  = 0,
	RADIO_MODEL_7610     = 7610,
	RADIO_MODEL_7851     = 7851,
	RADIO_MODEL_7760     = 7760,
	RADIO_MODEL_7300     = 7300,
	RADIO_MODEL_7300MK2  = 73002,   // IC-7300 Mark II (can't use 7300 again)
	RADIO_MODEL_9700     = 9700,
	RADIO_MODEL_705      = 705,
	RADIO_MODEL_905      = 905,
} radio_model_t;

//
// Parse frequency string (dot notation or plain Hz)
//
// Supports:
//   "14200000"     → 14200000 Hz
//   "14.200.000"   → 14200000 Hz
//   "14.200"       → 14200000 Hz  (right-padded)
//   "14."          → 14000000 Hz  (missing groups filled)
//   "3.630"        → 3630000 Hz
//
// Returns frequency in Hz, or 0 on parse error.
//

uint32_t freq_parse(const char *s);

//
// Validate frequency for specific radio model
//
// Returns:
//   0 if valid
//  -1 if out of range (logs error with specific range info)
//

int freq_validate(uint64_t freq_hz, radio_model_t model);

//
// Get human-readable frequency range for model
//

const char* freq_get_range_description(radio_model_t model);

#endif  // KAPPANHANG_FREQ_VALIDATION_H
