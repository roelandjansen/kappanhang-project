# hf-propagation.sh

Command-line HF propagation and solar weather overview for amateur radio operators.

## Output

- **UTC time**
- **Geomagnetic indices** — Kp, A index (running) from NOAA SWPC
- **NOAA Space Weather Scales** — R (radio blackout), S (solar radiation), G (geomagnetic)
- **Solar indices** — Solar Flux Index (SFI / 10.7cm), Sunspot Number
- **Solar wind** — speed, density, Bt, Bz (with color-coded southward warnings)
- **HF band conditions** — per-band day/night Good/Fair/Poor from N0NBH (hamqsl.com), with a local SFI/Kp-based estimate as fallback
- **Dourbes ionosonde** — foF2 (critical frequency) and MUF(3000) from the Belgian digisonde via GIRO DIDBase, plus links to the latest ionogram and KC2G real-time MUF map
- **Quick HF assessment** — plain-language propagation summary

All output is color-coded: green = good, yellow = marginal, red = poor/storm.

## Dependencies

- `bash` (4.x+)
- `curl`
- `awk` (gawk or mawk)
- `date` (GNU coreutils preferred; BSD date partially supported)

No Python, no Perl, no external libraries.

## Data Sources

| Source | URL | Update interval |
|--------|-----|-----------------|
| NOAA SWPC Kp | services.swpc.noaa.gov/products/noaa-planetary-k-index.json | 3 hours |
| NOAA SWPC Scales | services.swpc.noaa.gov/products/noaa-scales.json | ~minutes |
| NOAA SWPC SFI | services.swpc.noaa.gov/json/f107_cm_flux.json | daily |
| NOAA Solar Wind | services.swpc.noaa.gov/products/solar-wind/ | minutes |
| N0NBH | hamqsl.com/solarxml.php | 3 hours |
| GIRO DIDBase | lgdc.uml.edu/common/DIDBGetValues | 15 minutes |
| Dourbes ionogram | digisonde.oma.be/ionogif/latest.html | 15 minutes |
| KC2G MUF map | prop.kc2g.com | 15 minutes |

## Usage

```
chmod +x hf-propagation.sh
./hf-propagation.sh
```

## Notes

- The N0NBH XML feed at hamqsl.com sometimes returns a JavaScript redirect instead of XML data. When this happens, the script falls back to a rough band condition estimate derived from SFI and Kp values. The N0NBH data is more accurate as it incorporates X-ray background, proton flux, and aurora data in its calculations.
- The Dourbes digisonde (DB049) is the closest ionosonde to the Benelux region. The foF2 value directly indicates the highest frequency that will reflect vertically off the ionosphere overhead; MUF(3000) is the estimated maximum usable frequency for a 3000 km path.
- The GIRO station code can be changed by editing the `GIRO_STATION` variable. Other European stations include JR055 (Juliusruh, DE), RL052 (Chilton, UK), EB040 (Roquetes, ES).
