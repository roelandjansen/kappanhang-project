#ifndef KAPPANHANG_NETSTAT_H
#define KAPPANHANG_NETSTAT_H

#include <stdint.h>

//
// Network statistics tracking
//

void netstat_reset(void);                                       // Reset all statistics
void netstat_get(uint64_t* up_bps, uint64_t* down_bps,          // Get current stats
                 uint32_t* total, uint32_t* lost, uint32_t* retransmits);
void netstat_get_hourly_estimate(uint64_t* up_per_hour,         // Get hourly rate estimate
                                  uint64_t* down_per_hour);

//
// Update functions (called by network code)
//

void netstat_add_tx_bytes(uint64_t bytes);                      // Add transmitted bytes
void netstat_add_rx_bytes(uint64_t bytes);                      // Add received bytes
void netstat_add_rx_packet(void);                               // Increment received packet count
void netstat_add_lost_packet(void);                             // Increment lost packet count
void netstat_add_retransmit(void);                              // Increment retransmit count

//
// Utilities
//

const char* netstat_format_byte_count(uint64_t bytes);          // Format bytes for display (e.g., "1.2MB")

#endif // KAPPANHANG_NETSTAT_H
