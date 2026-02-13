#ifndef KAPPANHANG_NETSTAT_H
#define KAPPANHANG_NETSTAT_H

#include <stdint.h>

// Reset network statistics
void netstat_reset(void);

// Get current stats (returns up, down, lost, retransmits)
void netstat_get(uint64_t* up_bps, uint64_t* down_bps, 
                 uint32_t* lost, uint32_t* retransmits);

// Format byte count for display (e.g., "1.2MB")
const char* netstat_format_byte_count(uint64_t bytes);

// Update statistics (called by network code)
void netstat_add_tx_bytes(uint64_t bytes);
void netstat_add_rx_bytes(uint64_t bytes);
void netstat_add_lost_packet(void);
void netstat_add_retransmit(void);

#endif // KAPPANHANG_NETSTAT_H
