# Changelog — hf-propagation.sh

All notable changes to this project will be documented in this file.

## [1.6.0] — 2026-04-05

### Added

#### Real-Time Propagation Spots
- New `-P` option displays live propagation data from three sources:
  - **WSPR** (wsprnet.org) — passive beacon network, ~2 hour window
  - **PSKReporter** (pskreporter.info) — active FT8/CW receivers, 1 hour window
  - **DXWatch** (dxwatch.com) — human DX cluster spots
- Band-by-band activity summary with color coding:
  - Green: high activity (≥20 WSPR, ≥50 PSK, ≥10 DX)
  - Yellow: moderate activity
  - Dim: low/no activity
- WSPR statistics include average SNR and average distance per band

#### TSV Export (Machine-Readable Output)
- `-w BAND` — Export WSPR spots as TSV (bands: 10, 12, 15, 17, 20, 30, 40, 80)
- `-d` — Export DXWatch cluster spots as TSV
- `-k` — Export PSKReporter active receivers as TSV
- All exports include timestamp header and column headers
- Combine with filters: `-w 20 -t PA` exports 20m WSPR from PA* stations

#### Callsign Filtering
- `-t PREFIX` — Filter spots by TX callsign prefix (e.g., `-t PA`, `-t VK`, `-t W`)
- `-r PREFIX` — Filter WSPR spots by RX callsign prefix
- Filters apply to both display (`-P`) and export (`-w`) modes

### Changed
- `-A` (show all) now includes propagation spots by default
- Updated data sources in header/footer to include WSPR, PSKReporter, DXWatch
- Version bump to 1.6.0

### Technical Notes
- WSPR parser handles wsprnet.org HTML table format
- DXWatch parser extracts spots from nested JSON structure
- PSKReporter counts `<activeReceiver>` elements (stations listening)
  - Note: PSKReporter API returns active receivers, not reception reports
  - Full spot data requires their web interface or different API access
- All parsers use POSIX-compatible awk for macOS compatibility

---

## [1.5.1] — Previous Release

### Features
- UTC time display (`-U`)
- Geomagnetic indices — Kp/A (`-G`)
- NOAA Space Weather Scales — R/S/G (`-N`)
- Solar indices — SFI, sunspots (`-I`)
- Solar wind — speed, density, Bt/Bz (`-W`)
- HF band conditions via N0NBH (`-H`)
- Ionosonde data from Dourbes DB049 (`-S`)
- Quick HF assessment (`-Q`)
- Maidenhead locator support for sunrise/sunset (`-l`)
- Verbose diagnostics (`-v`)

### Data Sources
- NOAA SWPC (services.swpc.noaa.gov)
- N0NBH (hamqsl.com)
- GIRO/Dourbes (lgdc.uml.edu)

---

## Usage Examples

```bash
# Full overview (all sections including spots)
./hf-propagation.sh -A

# Just propagation spots
./hf-propagation.sh -P

# Spots filtered by Dutch stations
./hf-propagation.sh -P -t PA

# Export 20m WSPR to file
./hf-propagation.sh -w 20 > wspr-20m.tsv

# Export 40m WSPR from PA stations
./hf-propagation.sh -w 40 -t PA > wspr-40m-pa.tsv

# Export DX cluster spots
./hf-propagation.sh -d > dxwatch.tsv

# Export PSKReporter receivers
./hf-propagation.sh -k > pskreporter.tsv

# Traditional usage (solar/geomag only)
./hf-propagation.sh -UGNIH
```

---

## Data Source Details

| Source | URL | Data Type | Update Rate |
|--------|-----|-----------|-------------|
| WSPR | wsprnet.org | Beacon spots | ~2 min |
| PSKReporter | pskreporter.info | Active receivers | Real-time |
| DXWatch | dxwatch.com | Cluster spots | Real-time |
| NOAA SWPC | services.swpc.noaa.gov | Solar/geomag | 1-3 min |
| N0NBH | hamqsl.com | Band conditions | ~15 min |
| GIRO Dourbes | lgdc.uml.edu | Ionosonde foF2/MUF | ~15 min |

---

## Known Limitations

1. **Dourbes ionosonde latency** — Data often lags 15-60+ minutes
2. **PSKReporter API** — Returns active receivers, not full reception reports; 
   actual spot data may require web interface
3. **WSPR limit** — wsprnet.org returns max 200 spots per query
4. **DXWatch comments** — Comments containing commas may cause minor parsing issues
