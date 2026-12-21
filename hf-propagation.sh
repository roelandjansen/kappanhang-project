#!/usr/bin/env bash
set -euo pipefail

# shellcheck disable=SC2059
# Reason: Color variables (RED, GREEN, YELLOW, etc.) are used in printf format
# strings throughout this script. These are readonly constants containing ANSI
# escape codes, not user input, so they're safe from format string attacks.

#
# Force C locale for numeric operations (dot as decimal separator)
#

export LC_NUMERIC=C

#
# hf-propagation.sh — HF propagation & solar weather overview
#
# Data sources:
#   NOAA SWPC  — Kp, A index, SFI, solar wind, NOAA scales
#   N0NBH      — HF band conditions (hamqsl.com)
#   GIRO       — Dourbes (DB049) ionosonde foF2/MUF
#
# Dependencies: curl, awk, date (GNU coreutils)
#

readonly VERSION="1.6.0"

#
#
# NOAA SWPC JSON endpoints

readonly URL_KP="https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json"
readonly URL_SCALES="https://services.swpc.noaa.gov/products/noaa-scales.json"
readonly URL_FLUX="https://services.swpc.noaa.gov/json/f107_cm_flux.json"
readonly URL_PLASMA="https://services.swpc.noaa.gov/products/solar-wind/plasma-2-hour.json"
readonly URL_MAG="https://services.swpc.noaa.gov/products/solar-wind/mag-2-hour.json"
readonly URL_SUNSPOT="https://services.swpc.noaa.gov/json/sunspot_report.json"

#
# N0NBH XML — HF band conditions
#

readonly URL_N0NBH="https://www.hamqsl.com/solarxml.php"

#
# GIRO DIDBase FastChar — Dourbes ionosonde (DB049)
#

readonly URL_GIRO_BASE="https://lgdc.uml.edu/common/DIDBGetValues"
readonly GIRO_STATION="DB049"

#
# Dourbes ionogram image (informational link only)
#

readonly URL_IONOGRAM="https://digisonde.oma.be/ionogif/latest.html"

#
# Real-time propagation spots
#

readonly URL_DXWATCH="https://dxwatch.com/dxsd1/s.php"

readonly CURL_OPTS="--silent --fail --max-time 10"
readonly BOLD=$'\033[1m'
readonly DIM=$'\033[2m'
readonly GREEN=$'\033[32m'
readonly YELLOW=$'\033[33m'
readonly RED=$'\033[31m'
readonly CYAN=$'\033[36m'
readonly RESET=$'\033[0m'

#
# Colored print helpers (avoids SC2059 warnings)
#

print_error() {
	# shellcheck disable=SC2059
	# shellcheck disable=SC2059
	printf "  ${RED}%s${RESET}\n" "$1"
}

print_dim() {
	# shellcheck disable=SC2059
	# shellcheck disable=SC2059
	printf "  ${DIM}%s${RESET}\n" "$1"
}

print_warning() {
	# shellcheck disable=SC2059
	# shellcheck disable=SC2059
	printf "  ${YELLOW}%s${RESET}\n" "$1"
}

print_success() {
	# shellcheck disable=SC2059
	# shellcheck disable=SC2059
	printf "  ${GREEN}%s${RESET}\n" "$1"
}

#
# Display flags
#

SHOW_TIME=0
SHOW_GEOMAG=0
SHOW_NOAA_SCALES=0
SHOW_SOLAR_INDICES=0
SHOW_SOLAR_WIND=0
SHOW_HF_BANDS=0
SHOW_IONOSONDE=0
SHOW_ASSESSMENT=0
SHOW_SPOTS=0
VERBOSE=0
LOCATOR=""
TX_PREFIX=""
RX_PREFIX=""
EXPORT_WSPR=""
EXPORT_DXWATCH=0
EXPORT_PSK=0

#
# Convert Maidenhead locator to lat/lon
# Supports 4-char (AA00) and 6-char (AA00aa) formats
# Returns: "lat lon" (space-separated)
#

maidenhead_to_latlon() {
	local GRID="$1"
	
	# Convert to uppercase for field/square, keep subsquare case
	local FIELD_LON FIELD_LAT SQUARE_LON SQUARE_LAT SUBSQ_LON SUBSQ_LAT
	
	# Extract components (case-insensitive)
	FIELD_LON=$(printf "%s" "$GRID" | cut -c1 | tr '[:lower:]' '[:upper:]')
	FIELD_LAT=$(printf "%s" "$GRID" | cut -c2 | tr '[:lower:]' '[:upper:]')
	SQUARE_LON=$(printf "%s" "$GRID" | cut -c3)
	SQUARE_LAT=$(printf "%s" "$GRID" | cut -c4)
	
	# Convert field (A-R = 0-17)
	local FLON_NUM FLAT_NUM
	FLON_NUM=$(printf "%d" "'$FIELD_LON")
	FLAT_NUM=$(printf "%d" "'$FIELD_LAT")
	FLON_NUM=$((FLON_NUM - 65))  # A=0
	FLAT_NUM=$((FLAT_NUM - 65))
	
	# Base longitude and latitude
	local LON LAT
	LON=$((FLON_NUM * 20 - 180))
	LAT=$((FLAT_NUM * 10 - 90))
	
	# Add square (0-9)
	LON=$((LON + SQUARE_LON * 2))
	LAT=$((LAT + SQUARE_LAT * 1))
	
	# Add subsquare if present (a-x = 0-23)
	if [ "${#GRID}" -ge 6 ]; then
		SUBSQ_LON=$(printf "%s" "$GRID" | cut -c5 | tr '[:upper:]' '[:lower:]')
		SUBSQ_LAT=$(printf "%s" "$GRID" | cut -c6 | tr '[:upper:]' '[:lower:]')
		
		local SLON_NUM SLAT_NUM
		SLON_NUM=$(printf "%d" "'$SUBSQ_LON")
		SLAT_NUM=$(printf "%d" "'$SUBSQ_LAT")
		SLON_NUM=$((SLON_NUM - 97))  # a=0
		SLAT_NUM=$((SLAT_NUM - 97))
		
		# Subsquare adds fractional degrees
		# Using integer arithmetic: multiply by 10000 for precision
		LON=$((LON * 10000 + SLON_NUM * 833))  # 2/24 * 10000 ≈ 833
		LAT=$((LAT * 10000 + SLAT_NUM * 417))  # 1/24 * 10000 ≈ 417
		
		# Add center offset (half subsquare)
		LON=$((LON + 417))
		LAT=$((LAT + 208))
		
		# Convert back to float
		printf "%d.%04d %d.%04d\n" $((LAT / 10000)) $((LAT % 10000)) $((LON / 10000)) $((LON % 10000))
	else
		# 4-character grid: use center of square
		LON=$((LON + 1))
		LAT=$((LAT + 0))
		printf "%d.5000 %d.0000\n" "$LAT" "$LON"
	fi
}

#
# Calculate sunrise/sunset times for given lat/lon and date
# Uses simplified algorithm (accurate to ~5 minutes)
# Args: lat lon year month day
# Returns: "sunrise_utc sunset_utc" in HH:MM format
#

calculate_sun_times() {
	local LAT="$1" LON="$2" YEAR="$3" MONTH="$4" DAY="$5"
	
	# Convert lat/lon to pure decimal (handle X.YYYY format)
	LAT=$(printf "%s" "$LAT" | awk '{printf "%.4f", $1}')
	LON=$(printf "%s" "$LON" | awk '{printf "%.4f", $1}')
	
	# Use sunwait-style calculation (portable)
	awk -v lat="$LAT" -v lon="$LON" -v y="$YEAR" -v m="$MONTH" -v d="$DAY" '
	function pi() { return 3.14159265359 }
	function rad(deg) { return deg * pi() / 180 }
	function deg(rad) { return rad * 180 / pi() }
	
	# arcsin approximation (Taylor series, accurate for small angles)
	function asin_approx(x) {
		return x + (x*x*x)/6 + (3*x*x*x*x*x)/40
	}
	
	# arccos using asin
	function acos_approx(x) {
		return pi()/2 - asin_approx(x)
	}
	
	BEGIN {
		# Calculate day number
		if (m <= 2) { y--; m += 12 }
		a = int(y / 100)
		b = 2 - a + int(a / 4)
		jd = int(365.25 * (y + 4716)) + int(30.6001 * (m + 1)) + d + b - 1524.5
		n = jd - 2451545.0
		
		# Mean anomaly
		M = (357.5291 + 0.98560028 * n) * pi() / 180
		while (M > 2*pi()) M -= 2*pi()
		while (M < 0) M += 2*pi()
		
		# Equation of center (simplified)
		C = (1.9148 * sin(M) + 0.0200 * sin(2*M)) * pi() / 180
		
		# Ecliptic longitude
		L = (280.4665 + 0.98564736 * n) * pi() / 180 + C
		while (L > 2*pi()) L -= 2*pi()
		while (L < 0) L += 2*pi()
		
		# Declination (simplified)
		decl = asin_approx(sin(L) * 0.39779)  # sin(23.44°) ≈ 0.39779
		
		# Hour angle
		lat_r = rad(lat)
		cos_ha = (sin(rad(-0.833)) - sin(lat_r) * sin(decl)) / (cos(lat_r) * cos(decl))
		
		# Check for polar day/night
		if (cos_ha > 1) {
			print "00:00 00:00"  # Polar night
			exit
		}
		if (cos_ha < -1) {
			print "00:00 23:59"  # Polar day
			exit
		}
		
		ha = acos_approx(cos_ha)
		ha_deg = deg(ha)
		
		# Solar noon (UTC)
		noon_utc = 12 - lon / 15
		
		# Sunrise/sunset
		sunrise_utc = noon_utc - ha_deg / 15
		sunset_utc = noon_utc + ha_deg / 15
		
		# Normalize
		while (sunrise_utc < 0) sunrise_utc += 24
		while (sunrise_utc >= 24) sunrise_utc -= 24
		while (sunset_utc < 0) sunset_utc += 24
		while (sunset_utc >= 24) sunset_utc -= 24
		
		# Format
		sr_h = int(sunrise_utc)
		sr_m = int((sunrise_utc - sr_h) * 60)
		ss_h = int(sunset_utc)
		ss_m = int((sunset_utc - ss_h) * 60)
		
		printf "%02d:%02d %02d:%02d\n", sr_h, sr_m, ss_h, ss_m
	}
	'
}

#
# Print usage
#

usage() {
	cat <<-EOF
	Usage: ${0##*/} [OPTIONS]

	Display HF propagation & solar weather information.

	Options:
	  -A          Show all sections (default if no options given)
	  -U          UTC Time
	  -G          Geomagnetic Indices (Kp/A)
	  -N          NOAA Space Weather Scales (R/S/G)
	  -I          Solar Indices (SFI, sunspots)
	  -W          Solar Wind (speed, density, Bt/Bz)
	  -H          HF Band Conditions (N0NBH)
	  -S          Ionosonde — Dourbes (DB049)
	  -P          Propagation Spots (WSPR, PSKReporter, DXWatch)
	  -Q          Quick HF Assessment
	  -l LOCATOR  Maidenhead locator (e.g., JO22ma) for sunrise/sunset times
	  -t PREFIX   TX callsign prefix filter for spots (e.g., PA, W, VK)
	  -r PREFIX   RX callsign prefix filter for WSPR spots
	  -v          Verbose mode (show fetch diagnostics)
	  -h          Show this help message

	TSV Export (machine-readable output):
	  -w BAND     Export WSPR spots as TSV (band: 10, 12, 15, 17, 20, 30, 40, 60, 80, 160)
	  -d          Export DXWatch spots as TSV
	  -k          Export PSKReporter active receivers as TSV

	Examples:
	  ${0##*/} -A              Show all sections
	  ${0##*/} -P              Show real-time propagation spots
	  ${0##*/} -P -t PA        Show spots filtered by PA* prefix
	  ${0##*/} -w 20           Export 20m WSPR spots as TSV
	  ${0##*/} -w 40 -t PA     Export 40m WSPR spots from PA* stations
	  ${0##*/} -d              Export DXWatch cluster spots as TSV
	  ${0##*/} -l JO22ma       Use Maidenhead locator for sunrise/sunset

	EOF
}

#
# Print a section header
#

section() {
	# shellcheck disable=SC2059
	printf "\n${BOLD}${CYAN}=== %s ===${RESET}\n" "$1"
}

#
# Print a labeled value
#

field() {
	# shellcheck disable=SC2059
	printf "  ${BOLD}%-22s${RESET} %s\n" "$1:" "$2"
}

#
# Fetch a URL, return raw text; empty string on failure
#

fetch() {
	if [ "$VERBOSE" -eq 1 ]; then
		local RESULT HTTP_CODE
		# shellcheck disable=SC2086
		RESULT=$(curl ${CURL_OPTS} -w "\n%{http_code}" "$1" 2>&1)
		HTTP_CODE=$(printf "%s" "$RESULT" | tail -1)
		RESULT=$(printf "%s" "$RESULT" | sed '$d')
		
		if [ "$HTTP_CODE" = "000" ]; then
	# shellcheck disable=SC2059
			printf "${DIM}[VERBOSE] %s: connection failed${RESET}\n" "$1" >&2
		elif [ "$HTTP_CODE" = "200" ]; then
	# shellcheck disable=SC2059
			printf "${DIM}[VERBOSE] %s: OK (%s bytes)${RESET}\n" "$1" "${#RESULT}" >&2
		else
	# shellcheck disable=SC2059
			printf "${DIM}[VERBOSE] %s: HTTP %s${RESET}\n" "$1" "$HTTP_CODE" >&2
		fi
		
		printf "%s" "$RESULT"
	else
		# shellcheck disable=SC2086
		curl ${CURL_OPTS} "$1" 2>/dev/null || printf ""
	fi
}

#
# Extract field from last JSON object in NOAA array.
# NOAA changed Kp format from array-of-arrays to array-of-objects.
# Usage: noaa_extract_field "field_name"
#

noaa_extract_field() {
	local FIELD="$1"
	sed 's/.*\({[^}]*}\)$/\1/' | grep -o "\"${FIELD}\":[^,}]*" | tail -1 | sed "s/\"${FIELD}\"://" | sed 's/"//g'
}

#
# Extract last array from array-of-arrays JSON (for solar wind data).
# Solar wind APIs still use: [["hdr",...],["val",...],["val",...]]
#

noaa_last_record() {
	sed 's/.*\[\([^]]*\)\]]/[\1]/'
}

#
# Extract the Nth quoted field from an array.
# Field 1 = first quoted value, field 2 = second, etc.
#

quoted_field() {
	local N="$1"
	awk -F'"' -v n="$N" '{c=0; for(i=2;i<=NF;i+=2){c++; if(c==n){print $i; exit}}}'
}

#
# Colorize a Kp value: <=3 green, 4-5 yellow, >=6 red
#

# shellcheck disable=SC2059
color_kp() {
	local KP="$1"
	local KP_INT
	KP_INT=$(printf "%.0f" "$KP" 2>/dev/null || printf "0")
	if [ "$KP_INT" -le 3 ]; then
		printf "${GREEN}%s${RESET}" "$KP"
	elif [ "$KP_INT" -le 5 ]; then
		printf "${YELLOW}%s${RESET}" "$KP"
	else
		printf "${RED}%s${RESET}" "$KP"
	fi
}

#
# Colorize band condition text (Good/Fair/Poor)
#

# shellcheck disable=SC2059
color_band() {
	case "$1" in
		Good)	printf "${GREEN}%s${RESET}" "$1" ;;
		Fair)	printf "${YELLOW}%s${RESET}" "$1" ;;
		Poor)	printf "${RED}%s${RESET}" "$1" ;;
		*)	printf "%s" "$1" ;;
	esac
}

#
# Display UTC time
#

show_time() {
	section "UTC Time"
	printf "  %s\n" "$(date -u '+%Y-%m-%d %H:%M:%S UTC')"
	
	# If locator provided, show sunrise/sunset
	if [ -n "$LOCATOR" ]; then
		local LATLON YEAR MONTH DAY SUNRISE SUNSET
		
		LATLON=$(maidenhead_to_latlon "$LOCATOR")
		if [ -z "$LATLON" ]; then
			printf "  ${DIM}Invalid Maidenhead locator: %s${RESET}\n" "$LOCATOR"
			return
		fi
		
		# Extract lat/lon
		local LAT LON
		LAT=$(printf "%s" "$LATLON" | awk '{print $1}')
		LON=$(printf "%s" "$LATLON" | awk '{print $2}')
		
		# Get current date
		YEAR=$(date -u '+%Y')
		MONTH=$(date -u '+%m')
		DAY=$(date -u '+%d')
		
		# Calculate sunrise/sunset
		local TIMES
		TIMES=$(calculate_sun_times "$LAT" "$LON" "$YEAR" "$MONTH" "$DAY")
		SUNRISE=$(printf "%s" "$TIMES" | awk '{print $1}')
		SUNSET=$(printf "%s" "$TIMES" | awk '{print $2}')
		
		printf "\n"
		field "Location" "$LOCATOR (${LAT}° ${LON}°)"
		field "Sunrise UTC" "$SUNRISE"
		field "Sunset UTC" "$SUNSET"
		
		# Calculate gray line windows (±30 min)
		local SR_START SR_END SS_START SS_END
		SR_START=$(date -u -d "$SUNRISE UTC 30 minutes ago" '+%H:%M' 2>/dev/null || \
		           awk -v t="$SUNRISE" 'BEGIN{split(t,a,":"); h=a[1]; m=a[2]-30; if(m<0){h--; m+=60} printf "%02d:%02d", h, m}')
		SR_END=$(date -u -d "$SUNRISE UTC 30 minutes" '+%H:%M' 2>/dev/null || \
		         awk -v t="$SUNRISE" 'BEGIN{split(t,a,":"); h=a[1]; m=a[2]+30; if(m>=60){h++; m-=60} printf "%02d:%02d", h, m}')
		SS_START=$(date -u -d "$SUNSET UTC 30 minutes ago" '+%H:%M' 2>/dev/null || \
		           awk -v t="$SUNSET" 'BEGIN{split(t,a,":"); h=a[1]; m=a[2]-30; if(m<0){h--; m+=60} printf "%02d:%02d", h, m}')
		SS_END=$(date -u -d "$SUNSET UTC 30 minutes" '+%H:%M' 2>/dev/null || \
		         awk -v t="$SUNSET" 'BEGIN{split(t,a,":"); h=a[1]; m=a[2]+30; if(m>=60){h++; m-=60} printf "%02d:%02d", h, m}')
		
		field "Gray line (AM)" "$SR_START - $SR_END UTC"
		field "Gray line (PM)" "$SS_START - $SS_END UTC"
	fi
}

#
# Fetch and display NOAA Kp index (latest 3-hourly)
# JSON: [["time_tag","Kp","a_running","station_count"],["2026-...",val,...],...]
#

show_kp() {
	section "Geomagnetic Indices"

	local DATA
	DATA=$(fetch "$URL_KP")
	if [ -z "$DATA" ]; then
	# shellcheck disable=SC2059
		printf "  ${RED}Failed to fetch Kp data${RESET}\n"
		return
	fi

	local KP_TIME KP_VAL A_VAL
	KP_TIME=$(printf "%s" "$DATA" | noaa_extract_field "time_tag")
	KP_VAL=$(printf "%s" "$DATA" | noaa_extract_field "Kp")
	A_VAL=$(printf "%s" "$DATA" | noaa_extract_field "a_running")

	field "Kp index" "$(color_kp "$KP_VAL")"
	field "A index (running)" "$A_VAL"
	field "Measurement time" "$KP_TIME"
}

#
# Fetch and display NOAA space weather scales (R/S/G)
# JSON: {"0":{...current...},"1":{...forecast today...},"2":{...tomorrow...},
#        "3":{...day after...},"-1":{...yesterday...}}
# Block "0" = current observed; "1"/"2"/"3" = forecast; "-1" = yesterday
#

show_scales() {
	section "NOAA Space Weather Scales"

	local DATA
	DATA=$(fetch "$URL_SCALES")
	if [ -z "$DATA" ]; then
	# shellcheck disable=SC2059
		printf "  ${RED}Failed to fetch NOAA scales${RESET}\n"
		return
	fi

	#
	# Helper: isolate a top-level block from the JSON by key.
	# Uses brace counting to find the matching closing brace.
	#

	get_block() {
		local JSON="$1" BKEY="$2"
		printf "%s" "$JSON" | awk -v key="\"${BKEY}\": {" '{
			idx = index($0, key)
			if(idx == 0) next
			rest = substr($0, idx + length(key))
			depth = 1; result = ""
			for(i = 1; i <= length(rest); i++) {
				c = substr(rest, i, 1)
				if(c == "{") depth++
				if(c == "}") depth--
				if(depth == 0) break
				result = result c
			}
			print result
		}'
	}

	#
	# Helper: from an isolated block, extract "TYPE": {..."FIELD": "value"...}
	#

	get_field() {
		local BLOCK="$1" TYPE="$2" FIELD="$3"
		printf "%s" "$BLOCK" | sed -n \
			"s/.*\"${TYPE}\"[[:space:]]*:[[:space:]]*{[^}]*\"${FIELD}\"[[:space:]]*:[[:space:]]*\"\([^\"]*\)\".*/\1/p" \
			| head -1
	}

	#
	# Format a scale value for display
	#

	format_scale() {
		local PREFIX="$1" SCALE="$2" TEXT="$3"
		if [ -z "$SCALE" ] || [ "$SCALE" = "0" ]; then
	# shellcheck disable=SC2059
			printf "${GREEN}%s0 — none${RESET}" "$PREFIX"
		elif [ "$SCALE" -le 2 ] 2>/dev/null; then
	# shellcheck disable=SC2059
			printf "${YELLOW}%s%s — %s${RESET}" "$PREFIX" "$SCALE" "$TEXT"
		else
	# shellcheck disable=SC2059
			printf "${RED}%s%s — %s${RESET}" "$PREFIX" "$SCALE" "$TEXT"
		fi
	}

	#
	# --- Current observed (block "0") ---
	#

	local B0
	B0=$(get_block "$DATA" "0")

	local R_SCALE S_SCALE G_SCALE R_TEXT S_TEXT G_TEXT
	R_SCALE=$(get_field "$B0" "R" "Scale")
	S_SCALE=$(get_field "$B0" "S" "Scale")
	G_SCALE=$(get_field "$B0" "G" "Scale")
	R_TEXT=$(get_field "$B0" "R" "Text")
	S_TEXT=$(get_field "$B0" "S" "Text")
	G_TEXT=$(get_field "$B0" "G" "Text")

	field "Radio blackout (R)" "$(format_scale R "$R_SCALE" "$R_TEXT")"
	field "Solar radiation (S)" "$(format_scale S "$S_SCALE" "$S_TEXT")"
	field "Geomagnetic (G)" "$(format_scale G "$G_SCALE" "$G_TEXT")"

	#
	# --- Forecast (blocks "1", "2", "3") ---
	#

	local FC_PARTS=""
	local BLOCK_KEY DAY_LABEL FC_BLOCK FC_G FC_G_TEXT FC_R_PROB FC_ITEMS
	for BLOCK_KEY in 1 2 3; do
		case "$BLOCK_KEY" in
			1) DAY_LABEL="today" ;;
			2) DAY_LABEL="tomorrow" ;;
			3) DAY_LABEL="day after" ;;
		esac

		FC_BLOCK=$(get_block "$DATA" "$BLOCK_KEY")
		FC_G=$(get_field "$FC_BLOCK" "G" "Scale")
		FC_G_TEXT=$(get_field "$FC_BLOCK" "G" "Text")
		FC_R_PROB=$(get_field "$FC_BLOCK" "R" "MinorProb")
		FC_ITEMS=""

		if [ -n "$FC_G" ] && [ "$FC_G" != "0" ]; then
			FC_ITEMS="G${FC_G} ${FC_G_TEXT}"
		fi

		if [ -n "$FC_R_PROB" ] && [ "$FC_R_PROB" != "0" ]; then
			if [ -n "$FC_ITEMS" ]; then
				FC_ITEMS="${FC_ITEMS}, R ${FC_R_PROB}%"
			else
				FC_ITEMS="R ${FC_R_PROB}%"
			fi
		fi

		if [ -n "$FC_ITEMS" ]; then
			if [ -n "$FC_PARTS" ]; then
				FC_PARTS="${FC_PARTS}; ${DAY_LABEL}: ${FC_ITEMS}"
			else
				FC_PARTS="${DAY_LABEL}: ${FC_ITEMS}"
			fi
		fi
	done

	if [ -n "$FC_PARTS" ]; then
		field "Forecast" "$FC_PARTS"
	else
		field "Forecast" "${DIM}quiet${RESET}"
	fi

	#
	# --- Yesterday (block "-1") ---
	#
	
	local BM1 Y_R Y_G Y_R_TEXT Y_G_TEXT Y_ITEMS=""
	BM1=$(get_block "$DATA" "-1")
	Y_R=$(get_field "$BM1" "R" "Scale")
	Y_G=$(get_field "$BM1" "G" "Scale")
	Y_R_TEXT=$(get_field "$BM1" "R" "Text")
	Y_G_TEXT=$(get_field "$BM1" "G" "Text")

	if [ -n "$Y_R" ] && [ "$Y_R" != "0" ]; then
		Y_ITEMS="R${Y_R} ${Y_R_TEXT}"
	fi

	if [ -n "$Y_G" ] && [ "$Y_G" != "0" ]; then
		if [ -n "$Y_ITEMS" ]; then
			Y_ITEMS="${Y_ITEMS}, G${Y_G} ${Y_G_TEXT}"
		else
			Y_ITEMS="G${Y_G} ${Y_G_TEXT}"
		fi
	fi

	if [ -n "$Y_ITEMS" ]; then
		field "Yesterday" "$Y_ITEMS"
	fi
}

#
# Fetch and display solar flux index and sunspot number
#

show_sfi() {
	section "Solar Indices"

	local FLUX_DATA SFI_VAL SFI_TIME
	FLUX_DATA=$(fetch "$URL_FLUX")

	if [ -z "$FLUX_DATA" ]; then
	# shellcheck disable=SC2059
		printf "  ${RED}Failed to fetch F10.7 flux data${RESET}\n"
	else
		#
		# F10.7 JSON: [{"time_tag":"...","flux":"..."}]
		# Multiple entries, find the last one
		#
		
		SFI_VAL=$(printf "%s" "$FLUX_DATA" | awk -v RS=',' '
			/"flux":/ { gsub(/.*"flux":/, ""); gsub(/[^0-9eE.+-]/, ""); v=$0 }
			END { if(v+0 != 0) printf "%.0f", v+0; else print v }
		')

		SFI_TIME=$(printf "%s" "$FLUX_DATA" | awk -v RS=',' '
			/"time_tag":/ { gsub(/.*"time_tag":"/, ""); gsub(/".*/, ""); t=$0 }
			END { print t }
		')

		if [ -n "$SFI_VAL" ]; then
			field "Solar flux (F10.7)" "$SFI_VAL sfu"
			if [ -n "$SFI_TIME" ]; then
				field "Measurement time" "$SFI_TIME"
			fi
		else
	# shellcheck disable=SC2059
			printf "  ${RED}Unable to parse flux data${RESET}\n"
		fi
	fi

	#
	# Sunspot number
	#
	
	local SSN_DATA SSN_VAL SSN_TIME
	SSN_DATA=$(fetch "$URL_SUNSPOT")

	if [ -z "$SSN_DATA" ]; then
	# shellcheck disable=SC2059
		printf "  ${DIM}Sunspot data unavailable${RESET}\n"
	else
		#
		# Sunspot JSON has similar structure, parse last entry
		#
		
		SSN_VAL=$(printf "%s" "$SSN_DATA" | awk -v RS=',' '
			/"ssn":/ { gsub(/.*"ssn":/, ""); gsub(/[^0-9]/, ""); v=$0 }
			END { print v }
		')

		SSN_TIME=$(printf "%s" "$SSN_DATA" | awk -v RS=',' '
			/"time_tag":/ { gsub(/.*"time_tag":"/, ""); gsub(/".*/, ""); t=$0 }
			END { print t }
		')

		if [ -n "$SSN_VAL" ]; then
			field "Sunspot number" "$SSN_VAL"
			if [ -n "$SSN_TIME" ]; then
				field "Observation time" "$SSN_TIME"
			fi
		fi
	fi
}

#
# Fetch and display solar wind speed, density, Bt, Bz
#

show_solar_wind() {
	section "Solar Wind"

	local PLASMA_DATA MAG_DATA

	PLASMA_DATA=$(fetch "$URL_PLASMA")
	MAG_DATA=$(fetch "$URL_MAG")

	if [ -z "$PLASMA_DATA" ] || [ -z "$MAG_DATA" ]; then
	# shellcheck disable=SC2059
		printf "  ${RED}Failed to fetch solar wind data${RESET}\n"
		return
	fi

	#
	# Both are JSON arrays of arrays, last entry is most recent
	# plasma-2-hour: [["time","density","speed","temperature"],...]
	# mag-2-hour:    [["time","bx","by","bz","lon","lat","bt"],...]
	#
	
	local P_LAST M_LAST
	P_LAST=$(printf "%s" "$PLASMA_DATA" | noaa_last_record)
	M_LAST=$(printf "%s" "$MAG_DATA" | noaa_last_record)

	local SPEED DENSITY BT BZ P_TIME
	SPEED=$(printf "%s" "$P_LAST" | quoted_field 3)
	DENSITY=$(printf "%s" "$P_LAST" | quoted_field 2)
	P_TIME=$(printf "%s" "$P_LAST" | quoted_field 1)

	BT=$(printf "%s" "$M_LAST" | quoted_field 7)
	BZ=$(printf "%s" "$M_LAST" | quoted_field 4)

	if [ -n "$SPEED" ] && [ "$SPEED" != "" ]; then
		field "Speed" "${SPEED} km/s"
	fi

	if [ -n "$DENSITY" ] && [ "$DENSITY" != "" ]; then
		field "Density" "${DENSITY} p/cm³"
	fi

	if [ -n "$BT" ] && [ "$BT" != "" ]; then
		field "Bt (total field)" "${BT} nT"
	fi

	if [ -n "$BZ" ] && [ "$BZ" != "" ]; then
		#
		# Bz < 0 (southward) is geoeffective and colored yellow/red
		#
		
		local BZ_FLOAT
		BZ_FLOAT=$(printf "%s" "$BZ" | awk '{ printf "%.1f", $0 }')
		local BZ_SIGN
		BZ_SIGN=$(printf "%s < 0" "$BZ_FLOAT" | awk '{ if($1 < 0) print "neg"; else print "pos" }')

		if [ "$BZ_SIGN" = "neg" ]; then
			field "Bz (GSM)" "${YELLOW}${BZ} nT (southward)${RESET}"
		else
			field "Bz (GSM)" "${BZ} nT"
		fi
	fi

	if [ -n "$P_TIME" ]; then
		field "Measurement time" "$P_TIME"
	fi
}

#
# Fetch and display HF band conditions from N0NBH XML
#

show_n0nbh_bands() {
	section "HF Band Conditions (N0NBH)"

	local XML
	XML=$(fetch "$URL_N0NBH")

	if [ -z "$XML" ]; then
	# shellcheck disable=SC2059
		printf "  ${RED}N0NBH data unavailable — using band estimate${RESET}\n"
		if [ "$VERBOSE" -eq 1 ]; then
	# shellcheck disable=SC2059
			printf "  ${DIM}[VERBOSE] Fetch returned empty response (timeout/connection failure)${RESET}\n"
		fi
		show_band_estimate
		return
	fi

	if [ "$VERBOSE" -eq 1 ]; then
	# shellcheck disable=SC2059
		printf "  ${DIM}[VERBOSE] XML size: %s bytes${RESET}\n" "${#XML}"
	# shellcheck disable=SC2059
		printf "  ${DIM}[VERBOSE] Looking for <band> tags...${RESET}\n"
	fi

	#
	# Parse out all <band> tags with their time/name attributes
	# XML can have attributes in any order:
	#   <band time="day" name="80m-40m">Good</band>
	#   <band name="80m-40m" time="day">Good</band>
	#
	# Strategy: extract each attribute separately, then combine
	#
	
	local BANDS=""
	BANDS=$(printf "%s" "$XML" | grep '<band ' | while IFS= read -r LINE; do
		local NAME TIME COND
		NAME=$(printf "%s" "$LINE" | sed -n 's/.*name="\([^"]*\)".*/\1/p')
		TIME=$(printf "%s" "$LINE" | sed -n 's/.*time="\([^"]*\)".*/\1/p')
		COND=$(printf "%s" "$LINE" | sed -n 's/.*>\([^<]*\)<.*/\1/p')
		if [ -n "$NAME" ] && [ -n "$TIME" ] && [ -n "$COND" ]; then
			printf "%s|%s|%s\n" "$NAME" "$TIME" "$COND"
		fi
	done)

	if [ -z "$BANDS" ]; then
	# shellcheck disable=SC2059
		printf "  ${DIM}Unable to parse N0NBH band data — using band estimate${RESET}\n"
		if [ "$VERBOSE" -eq 1 ]; then
			local BAND_COUNT
			BAND_COUNT=$(printf "%s" "$XML" | grep -c '<band ' || printf "0")
	# shellcheck disable=SC2059
			printf "  ${DIM}[VERBOSE] Found %s <band> tag(s) in XML${RESET}\n" "$BAND_COUNT"
			if [ "$BAND_COUNT" -gt 0 ]; then
	# shellcheck disable=SC2059
				printf "  ${DIM}[VERBOSE] Sample band tag:${RESET}\n"
				printf "%s" "$XML" | grep '<band ' | head -1 | sed 's/^/  /'
				printf "\n"
			fi
		fi
		show_band_estimate
		return
	fi

	if [ "$VERBOSE" -eq 1 ]; then
		local LINE_COUNT
		LINE_COUNT=$(printf "%s" "$BANDS" | wc -l)
	# shellcheck disable=SC2059
		printf "  ${DIM}[VERBOSE] Successfully parsed %s band entries${RESET}\n" "$LINE_COUNT"
	fi

	#
	# Also extract the N0NBH copy of indices for reference
	#
	
	local N0NBH_SFI N0NBH_A N0NBH_K N0NBH_SN N0NBH_XRAY
	N0NBH_SFI=$(printf "%s" "$XML" | sed -n 's/.*<solarflux>\([^<]*\)<\/solarflux>.*/\1/p')
	N0NBH_A=$(printf "%s" "$XML" | sed -n 's/.*<aindex>\([^<]*\)<\/aindex>.*/\1/p')
	N0NBH_K=$(printf "%s" "$XML" | sed -n 's/.*<kindex>\([^<]*\)<\/kindex>.*/\1/p')
	N0NBH_SN=$(printf "%s" "$XML" | sed -n 's/.*<sunspots>\([^<]*\)<\/sunspots>.*/\1/p')
	N0NBH_XRAY=$(printf "%s" "$XML" | sed -n 's/.*<xray>\([^<]*\)<\/xray>.*/\1/p')

	if [ -n "$N0NBH_SFI" ]; then
	# shellcheck disable=SC2059
		printf "\n  ${DIM}N0NBH indices: SFI = %s -- A = %s -- K = %s -- SN = %s -- X-ray = %s${RESET}\n\n" \
			"$N0NBH_SFI" "$N0NBH_A" "$N0NBH_K" "$N0NBH_SN" "$N0NBH_XRAY"
	fi

	#
	# Expand grouped bands (e.g., "80m-40m" → "80m" and "40m")
	# Keep condition for each individual band
	#
	
	local EXPANDED_BANDS=""
	EXPANDED_BANDS=$(printf "%s\n" "$BANDS" | while IFS='|' read -r BAND TIME COND; do
		# Check if band contains a dash (grouped bands like "80m-40m")
		if printf "%s" "$BAND" | grep -q -- '-'; then
			# Split on dash and output each band separately
			printf "%s\n" "$BAND" | tr '-' '\n' | while read -r SINGLE_BAND; do
				[ -n "$SINGLE_BAND" ] && printf "%s|%s|%s\n" "$SINGLE_BAND" "$TIME" "$COND"
			done
		else
			# Single band, output as-is
			printf "%s|%s|%s\n" "$BAND" "$TIME" "$COND"
		fi
	done)

	#
	# Collect day/night per band into associative-like output
	# Sort so bands appear in order, then print table
	#
	
	# shellcheck disable=SC2059
	printf "  ${BOLD}%-14s %-10s %-10s${RESET}\n" "Band" "Day" "Night"
	printf "  %-14s %-10s %-10s\n" "--------------" "----------" "----------"

	printf "%s\n" "$EXPANDED_BANDS" | awk -F'|' '
		function band_sort_key(b) {
			# Convert band to numeric value for sorting (lower number = higher frequency)
			# 160m=160, 80m=80, 40m=40, 30m=30, 20m=20, 17m=17, 15m=15, 12m=12, 10m=10
			gsub(/m/, "", b)
			return b+0
		}
		function cb(c,    pad) {
			pad = sprintf("%-10s", c)
			if(c=="Good") return "\033[32m" pad "\033[0m"
			if(c=="Fair") return "\033[33m" pad "\033[0m"
			if(c=="Poor") return "\033[31m" pad "\033[0m"
			return pad
		}
		{
			band=$1; time=$2; cond=$3
			if(time=="day") day[band]=cond
			if(time=="night") night[band]=cond
			if(!(band in seen)) { 
				order[++n]=band
				sort_key[band]=band_sort_key(band)
				seen[band]=1
			}
		}
		END {
			# Bubble sort by wavelength (descending: 160m first, 10m last)
			for(i=1; i<=n; i++) {
				for(j=i+1; j<=n; j++) {
					if(sort_key[order[i]] < sort_key[order[j]]) {
						tmp=order[i]; order[i]=order[j]; order[j]=tmp
					}
				}
			}
			for(i=1; i<=n; i++) {
				b=order[i]
				printf "  %-14s %s %s\n", b, cb(day[b]), cb(night[b])
			}
		}
	'
}

#
# Estimate HF band conditions from SFI and Kp when N0NBH is unavailable.
# Rough approximation only.
#

show_band_estimate() {
	local DATA KP_VAL SFI_VAL

	DATA=$(fetch "$URL_KP")
	KP_VAL=$(printf "%s" "$DATA" | noaa_extract_field "Kp")

	DATA=$(fetch "$URL_FLUX")
	SFI_VAL=$(printf "%s" "$DATA" | awk -v RS=',' '
		/"flux":/ { gsub(/.*"flux":/, ""); gsub(/[^0-9eE.+-]/, ""); v=$0 }
		END { if(v+0 != 0) printf "%.0f", v+0; else print v }
	')

	if [ -z "$KP_VAL" ] || [ -z "$SFI_VAL" ]; then
	# shellcheck disable=SC2059
		printf "  ${RED}Insufficient data for band estimate${RESET}\n"
		return
	fi

	local KP_INT SFI_INT
	KP_INT=$(printf "%.0f" "$KP_VAL")
	SFI_INT=$(printf "%.0f" "$SFI_VAL")

	# shellcheck disable=SC2059
	printf "\n  ${DIM}Rough estimate based on SFI=%s, Kp=%s${RESET}\n\n" "$SFI_INT" "$KP_VAL"
	# shellcheck disable=SC2059
	printf "  ${BOLD}%-14s %-12s${RESET}\n" "Band" "Estimate"
	printf "  %-14s %-12s\n" "--------------" "------------"

	#
	# High bands need high SFI, all bands hurt by high Kp
	#
	
	local C

	#
	# 10m
	#
	
	if [ "$SFI_INT" -ge 150 ] && [ "$KP_INT" -le 3 ]; then C="Good"
	elif [ "$SFI_INT" -ge 120 ] && [ "$KP_INT" -le 5 ]; then C="Fair"
	else C="Poor"; fi
	printf "  %-14s %-12b\n" "10m" "$(color_band "$C")"

	#
	# 12m
	#
	
	if [ "$SFI_INT" -ge 140 ] && [ "$KP_INT" -le 3 ]; then C="Good"
	elif [ "$SFI_INT" -ge 110 ] && [ "$KP_INT" -le 5 ]; then C="Fair"
	else C="Poor"; fi
	printf "  %-14s %-12b\n" "12m" "$(color_band "$C")"

	#
	# 15m
	#
	
	if [ "$SFI_INT" -ge 120 ] && [ "$KP_INT" -le 3 ]; then C="Good"
	elif [ "$SFI_INT" -ge 100 ] && [ "$KP_INT" -le 5 ]; then C="Fair"
	else C="Poor"; fi
	printf "  %-14s %-12b\n" "15m" "$(color_band "$C")"

	#
	# 17m
	#

	if [ "$SFI_INT" -ge 100 ] && [ "$KP_INT" -le 3 ]; then C="Good"
	elif [ "$SFI_INT" -ge 90 ] && [ "$KP_INT" -le 5 ]; then C="Fair"
	else C="Poor"; fi
	printf "  %-14s %-12b\n" "17m" "$(color_band "$C")"

	#
	# 20m
	#
	
	if [ "$SFI_INT" -ge 90 ] && [ "$KP_INT" -le 3 ]; then C="Good"
	elif [ "$SFI_INT" -ge 80 ] && [ "$KP_INT" -le 5 ]; then C="Fair"
	else C="Poor"; fi
	printf "  %-14s %-12b\n" "20m" "$(color_band "$C")"

	#
	# 30m
	#
	
	if [ "$KP_INT" -le 2 ]; then C="Good"
	elif [ "$KP_INT" -le 4 ]; then C="Fair"
	else C="Poor"; fi
	printf "  %-14s %-12b\n" "30m" "$(color_band "$C")"

	#
	# 40m
	#
	
	if [ "$KP_INT" -le 2 ]; then C="Good"
	elif [ "$KP_INT" -le 4 ]; then C="Fair"
	else C="Poor"; fi
	printf "  %-14s %-12b\n" "40m" "$(color_band "$C")"

	#
	# 80m
	#
	
	if [ "$KP_INT" -le 2 ]; then C="Good"
	elif [ "$KP_INT" -le 4 ]; then C="Fair"
	else C="Poor"; fi
	printf "  %-14s %-12b\n" "80m" "$(color_band "$C")"

	#
	# 160m
	#
	
	if [ "$KP_INT" -le 1 ]; then C="Good"
	elif [ "$KP_INT" -le 3 ]; then C="Fair"
	else C="Poor"; fi
	printf "  %-14s %-12b\n" "160m" "$(color_band "$C")"
}

#
# Fetch Dourbes ionosonde data from GIRO FastChar
#

show_ionosonde() {
	section "Ionosonde — Dourbes (DB049)"

	local TODAY YESTERDAY
	TODAY=$(date -u "+%Y.%m.%d")
	YESTERDAY=$(date -u -d "yesterday" "+%Y.%m.%d" 2>/dev/null \
		|| date -u -v-1d "+%Y.%m.%d" 2>/dev/null \
		|| printf "%s" "$TODAY")

	local GIRO_URL="${URL_GIRO_BASE}?ursiCode=${GIRO_STATION}&charName=foF2,MUFD&fromDate=${YESTERDAY}&toDate=${TODAY}&DMUF=3000"

	local DATA
	# shellcheck disable=SC2086
	DATA=$(curl ${CURL_OPTS} "$GIRO_URL" 2>/dev/null || printf "")

	if [ -z "$DATA" ]; then
	# shellcheck disable=SC2059
		printf "  ${DIM}GIRO data unavailable${RESET}\n"
		printf "  Ionogram: %s\n" "$URL_IONOGRAM"
		return
	fi

	#
	# FastChar returns a fixed-width text table with comment/header lines
	# Data lines start with a 4-digit year
	#
	
	local LAST_LINE
	LAST_LINE=$(printf "%s" "$DATA" | grep -E '^[0-9]{4}' | tail -1)

	if [ -z "$LAST_LINE" ]; then
	# shellcheck disable=SC2059
		printf "  ${DIM}No recent Dourbes data available${RESET}\n"
		printf "  Ionogram: %s\n" "$URL_IONOGRAM"
		return
	fi

	local FOF2 MUFD TIMESTAMP
	TIMESTAMP=$(printf "%s" "$LAST_LINE" | awk '{print $1}')
	FOF2=$(printf "%s" "$LAST_LINE" | awk '{print $3}')
	MUFD=$(printf "%s" "$LAST_LINE" | awk '{print $5}')

	#
	# Missing data is marked with --- or //
	#
	
	if printf "%s" "$FOF2" | grep -qF -- '---'; then
		FOF2="n/a (night/no reflection)"
	else
		FOF2="${FOF2} MHz"
	fi

	if printf "%s" "$MUFD" | grep -qF -- '---'; then
		MUFD="n/a"
	else
		MUFD="${MUFD} MHz"
	fi

	local CS
	CS=$(printf "%s" "$LAST_LINE" | awk '{print $2}')

	field "foF2 (critical freq)" "$FOF2"
	field "MUF(3000) D" "$MUFD"
	field "Confidence score" "${CS}/100"
	field "Measurement" "$TIMESTAMP"
	printf "\n"
	field "Latest ionogram" "$URL_IONOGRAM"
	field "Real-time MUF map" "https://prop.kc2g.com/"
}

#
# Quick propagation assessment based on Kp and SFI
#

show_assessment() {
	section "Quick HF Assessment"

	local DATA KP_VAL
	DATA=$(fetch "$URL_KP")
	KP_VAL=$(printf "%s" "$DATA" | noaa_extract_field "Kp")

	local FLUX_DATA SFI_VAL
	FLUX_DATA=$(fetch "$URL_FLUX")
	SFI_VAL=$(printf "%s" "$FLUX_DATA" | awk -v RS=',' '
		/"flux":/ { gsub(/.*"flux":/, ""); gsub(/[^0-9eE.+-]/, ""); v=$0 }
		END { if(v+0 != 0) printf "%.0f", v+0; else print v }
	')

	if [ -z "$KP_VAL" ] || [ -z "$SFI_VAL" ]; then
	# shellcheck disable=SC2059
		printf "  ${DIM}Insufficient data for assessment${RESET}\n"
		return
	fi

	local KP_INT SFI_INT
	KP_INT=$(printf "%.0f" "$KP_VAL")
	SFI_INT=$(printf "%.0f" "$SFI_VAL")

	printf "\n"

	if [ "$KP_INT" -ge 7 ]; then
	# shellcheck disable=SC2059
		printf "  ${RED}Severe geomagnetic storm — HF propagation severely degraded${RESET}\n"
	# shellcheck disable=SC2059
		printf "  ${RED}Expect blackout on many bands, polar paths unusable${RESET}\n"
	elif [ "$KP_INT" -ge 5 ]; then
	# shellcheck disable=SC2059
		printf "  ${YELLOW}Geomagnetic storm — HF propagation degraded${RESET}\n"
	# shellcheck disable=SC2059
		printf "  ${YELLOW}High-latitude and polar paths likely affected${RESET}\n"
	# shellcheck disable=SC2059
		printf "  ${YELLOW}Lower bands (40-80m) may still work for shorter paths${RESET}\n"
	elif [ "$KP_INT" -ge 4 ]; then
	# shellcheck disable=SC2059
		printf "  ${YELLOW}Unsettled conditions — some degradation possible${RESET}\n"
		if [ "$SFI_INT" -ge 120 ]; then
			printf "  Good SFI (%s) — higher bands should still open\n" "$SFI_INT"
		fi
	else
		if [ "$SFI_INT" -ge 150 ]; then
	# shellcheck disable=SC2059
			printf "  ${GREEN}Excellent conditions — high SFI (%s) and quiet geomagnetic (Kp %s)${RESET}\n" "$SFI_INT" "$KP_VAL"
	# shellcheck disable=SC2059
			printf "  ${GREEN}All bands potentially open, expect good DX on 10-20m${RESET}\n"
		elif [ "$SFI_INT" -ge 100 ]; then
	# shellcheck disable=SC2059
			printf "  ${GREEN}Good conditions — decent SFI (%s), quiet geomagnetic (Kp %s)${RESET}\n" "$SFI_INT" "$KP_VAL"
	# shellcheck disable=SC2059
			printf "  ${GREEN}20m reliable, 15-17m likely open daytime, 10m possible${RESET}\n"
		else
	# shellcheck disable=SC2059
			printf "  ${YELLOW}Quiet conditions — low SFI (%s), quiet geomagnetic (Kp %s)${RESET}\n" "$SFI_INT" "$KP_VAL"
	# shellcheck disable=SC2059
			printf "  ${YELLOW}Stick to 20-40m for best results, higher bands unlikely${RESET}\n"
		fi
	fi

	printf "\n"
}

#
# ============================================================================
# Real-time Propagation Spots (WSPR, PSKReporter, DXWatch)
# ============================================================================
#

#
# Fetch WSPR spots from wsprnet.org
# Args: band limit [tx_call] [rx_call]
#

fetch_wspr_raw() {
	local BAND="${1:-20}"
	local LIMIT="${2:-100}"
	local TX_CALL="${3:-}"
	local RX_CALL="${4:-}"

	local URL="https://www.wsprnet.org/olddb?mode=html&band=${BAND}&limit=${LIMIT}"

	[ -n "$TX_CALL" ] && URL="${URL}&findcall=${TX_CALL}"
	[ -n "$RX_CALL" ] && URL="${URL}&findreporter=${RX_CALL}"

	# shellcheck disable=SC2086
	curl ${CURL_OPTS} --location "$URL" 2>/dev/null
}

#
# Parse WSPR HTML to TSV
#

parse_wspr_html() {
	awk '
	/<tr id="(even|odd)row">/ {
		line = $0
		gsub(/<tr[^>]*>/, "", line)
		gsub(/<\/tr>/, "", line)
		n = split(line, cells, /<\/td>/)
		if (n >= 11) {
			for (i = 1; i <= n; i++) {
				gsub(/<td[^>]*>/, "", cells[i])
				gsub(/&nbsp;/, "", cells[i])
				gsub(/^[[:space:]]+|[[:space:]]+$/, "", cells[i])
			}
			if (cells[2] ~ /^[A-Z0-9]/) {
				printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", \
					cells[1], cells[2], cells[3], cells[4], cells[5], \
					cells[6], cells[7], cells[9], cells[10], cells[11]
			}
		}
	}
	'
}

#
# Get WSPR statistics for a band
# Args: band [tx_prefix] [rx_prefix]
# Output: count avg_snr avg_dist
#

wspr_stats() {
	local BAND="${1:-20}"
	local TX_PREFIX="${2:-}"
	local RX_PREFIX="${3:-}"

	local RAW SPOTS
	RAW=$(fetch_wspr_raw "$BAND" 200)
	SPOTS=$(printf "%s" "$RAW" | parse_wspr_html)

	if [ -n "$TX_PREFIX" ]; then
		SPOTS=$(printf "%s" "$SPOTS" | awk -F'\t' -v p="$TX_PREFIX" '$2 ~ "^"p')
	fi

	if [ -n "$RX_PREFIX" ]; then
		SPOTS=$(printf "%s" "$SPOTS" | awk -F'\t' -v p="$RX_PREFIX" '$8 ~ "^"p')
	fi

	printf "%s" "$SPOTS" | awk -F'\t' '
	BEGIN { count = 0; snr_sum = 0; dist_sum = 0 }
	NF >= 10 {
		count++
		snr_sum += $4
		dist_sum += $10
	}
	END {
		if (count > 0) {
			printf "%d\t%.1f\t%.0f\n", count, snr_sum/count, dist_sum/count
		} else {
			printf "0\t0\t0\n"
		}
	}'
}

#
# Fetch DXWatch spots (JSON)
#

fetch_dxwatch_raw() {
	local LIMIT="${1:-100}"
	# shellcheck disable=SC2086
	curl ${CURL_OPTS} "${URL_DXWATCH}?s=0&r=${LIMIT}" 2>/dev/null
}

#
# Parse DXWatch JSON to TSV
#

dxwatch_spots() {
	local LIMIT="${1:-100}"
	local RAW
	RAW=$(fetch_dxwatch_raw "$LIMIT")

	printf "%s" "$RAW" | \
	grep -oE '\["[A-Z0-9/]+",[-0-9.]+,"[^"]*","[^"]*","[^"]*",[0-9]+,[0-9]+,[01]\]' | \
	while IFS= read -r SPOT; do
		SPOT="${SPOT#[}"
		SPOT="${SPOT%]}"
		printf "%s\n" "$SPOT" | awk -F',' '
		{
			spotter = $1; gsub(/"/, "", spotter)
			freq = $2
			dx = $3; gsub(/"/, "", dx)
			time_str = $5; gsub(/"/, "", time_str)
			band = $7
			if (spotter != "" && dx != "") {
				printf "%s\t%s\t%s\t%s\t%s\n", spotter, freq, dx, time_str, band
			}
		}'
	done
}

#
# Count DXWatch spots by band code
# Band codes: 7=80m, 12=40m, 17=30m, 22=20m, 27=17m, 32=15m, 37=12m, 42=10m
#

dxwatch_count_band() {
	local SPOTS="$1"
	local BAND_CODE="$2"
	printf "%s" "$SPOTS" | awk -F'\t' -v bc="$BAND_CODE" '$NF == bc { count++ } END { print count+0 }'
}

#
# Fetch PSKReporter active receivers (XML)
#

fetch_pskreporter_raw() {
	local MODE="${1:-}"
	local SECONDS="${2:-3600}"
	local URL="https://retrieve.pskreporter.info/query?flowStartSeconds=-${SECONDS}"
	[ -n "$MODE" ] && URL="${URL}&mode=${MODE}"
	# shellcheck disable=SC2086
	curl ${CURL_OPTS} "$URL" 2>/dev/null
}

#
# Parse PSKReporter XML — extract activeReceiver elements to TSV
#

parse_pskreporter_tsv() {
	awk '
	/<activeReceiver / {
		line = $0
		call = ""; grid = ""; freq = ""; mode = ""; dxcc = ""; software = ""
		
		if (match(line, /callsign="[^"]+"/)) {
			call = substr(line, RSTART+10, RLENGTH-11)
		}
		if (match(line, /locator="[^"]+"/)) {
			grid = substr(line, RSTART+9, RLENGTH-10)
		}
		if (match(line, /frequency="[^"]+"/)) {
			freq = substr(line, RSTART+11, RLENGTH-12)
		}
		if (match(line, /mode="[^"]+"/)) {
			mode = substr(line, RSTART+6, RLENGTH-7)
		}
		if (match(line, /DXCC="[^"]+"/)) {
			dxcc = substr(line, RSTART+6, RLENGTH-7)
		}
		if (match(line, /decoderSoftware="[^"]+"/)) {
			software = substr(line, RSTART+17, RLENGTH-18)
		}
		
		if (call != "") {
			printf "%s\t%s\t%s\t%s\t%s\t%s\n", call, grid, freq, mode, dxcc, software
		}
	}
	'
}

#
# Parse PSKReporter XML — count activeReceiver elements by frequency band
#

pskreporter_count_band() {
	local RAW="$1"
	local FREQ_LOW="$2"
	local FREQ_HIGH="$3"

	printf "%s" "$RAW" | awk -v low="$FREQ_LOW" -v high="$FREQ_HIGH" '
	/<activeReceiver / {
		if (match($0, /frequency="[0-9]+"/)) {
			freq = substr($0, RSTART+11, RLENGTH-12)
			if (freq+0 >= low && freq+0 <= high) count++
		}
	}
	END { print count+0 }
	'
}

#
# ============================================================================
# TSV Export Functions
# ============================================================================
#

#
# Export WSPR spots as TSV
# Args: band [tx_prefix] [rx_prefix]
#

export_wspr_tsv() {
	local BAND="${1:-20}"
	local TX_PREFIX="${2:-}"
	local RX_PREFIX="${3:-}"

	local UTC_NOW
	UTC_NOW=$(date -u "+%Y-%m-%d %H:%M UTC")

	printf "# WSPR %sm spots, %s\n" "$BAND" "$UTC_NOW"
	[ -n "$TX_PREFIX" ] && printf "# TX filter: %s*\n" "$TX_PREFIX"
	[ -n "$RX_PREFIX" ] && printf "# RX filter: %s*\n" "$RX_PREFIX"
	printf "timestamp\ttx_call\tfreq_mhz\tsnr\tdrift\ttx_grid\tpower_dbm\trx_call\trx_grid\tdist_km\n"

	local RAW SPOTS
	RAW=$(fetch_wspr_raw "$BAND" 200)
	SPOTS=$(printf "%s" "$RAW" | parse_wspr_html)

	if [ -n "$TX_PREFIX" ]; then
		SPOTS=$(printf "%s" "$SPOTS" | awk -F'\t' -v p="$TX_PREFIX" '$2 ~ "^"p')
	fi

	if [ -n "$RX_PREFIX" ]; then
		SPOTS=$(printf "%s" "$SPOTS" | awk -F'\t' -v p="$RX_PREFIX" '$8 ~ "^"p')
	fi

	printf "%s\n" "$SPOTS"
}

#
# Export DXWatch spots as TSV
#

export_dxwatch_tsv() {
	local UTC_NOW
	UTC_NOW=$(date -u "+%Y-%m-%d %H:%M UTC")

	printf "# DXWatch spots, %s\n" "$UTC_NOW"
	printf "spotter\tfreq_khz\tdx_call\ttime\tband_code\n"

	dxwatch_spots 200
}

#
# Export PSKReporter active receivers as TSV
#

export_pskreporter_tsv() {
	local UTC_NOW
	UTC_NOW=$(date -u "+%Y-%m-%d %H:%M UTC")

	printf "# PSKReporter active receivers, %s\n" "$UTC_NOW"
	printf "callsign\tgrid\tfreq_hz\tmode\tdxcc\tsoftware\n"

	fetch_pskreporter_raw "" 3600 | parse_pskreporter_tsv
}

#
# Display propagation spots summary
#

show_spots() {
	section "Real-Time Propagation Spots"

	local TX_FILTER="${TX_PREFIX:-}"

	#
	# WSPR
	#

	# shellcheck disable=SC2059
	printf "\n  ${DIM}── WSPR Activity (last ~2 hours"
	[ -n "$TX_FILTER" ] && printf ", TX: %s*" "$TX_FILTER"
	# shellcheck disable=SC2059
	printf ") ──${RESET}\n"

	local BANDS="10 12 15 17 20 30 40 60 80 160"
	local BAND STATS COUNT AVG_SNR AVG_DIST COLOR

	for BAND in $BANDS; do
		STATS=$(wspr_stats "$BAND" "$TX_FILTER" "")
		COUNT=$(printf "%s" "$STATS" | cut -f1)
		AVG_SNR=$(printf "%s" "$STATS" | cut -f2)
		AVG_DIST=$(printf "%s" "$STATS" | cut -f3)

		if [ "$COUNT" -ge 20 ]; then
			COLOR="${GREEN}"
		elif [ "$COUNT" -ge 5 ]; then
			COLOR="${YELLOW}"
		else
			COLOR="${DIM}"
		fi

		if [ "$COUNT" -gt 0 ]; then
			# shellcheck disable=SC2059
			printf "  %5s ${COLOR}%4d spots${RESET}  avg SNR: %+4.0f dB  avg dist: %5.0f km\n" \
				"${BAND}m" "$COUNT" "$AVG_SNR" "$AVG_DIST"
		else
			# shellcheck disable=SC2059
			printf "  %5s ${DIM}   0 spots${RESET}\n" "${BAND}m"
		fi
	done

	#
	# PSKReporter
	#

	# shellcheck disable=SC2059
	printf "\n  ${DIM}── PSKReporter Activity (last hour) ──${RESET}\n"

	local PSK_RAW
	PSK_RAW=$(fetch_pskreporter_raw "" 3600)

	if [ -z "$PSK_RAW" ]; then
		print_dim "PSKReporter data unavailable"
	else
		local FREQ_RANGES="10:28000000:29700000 12:24890000:24990000 15:21000000:21450000 17:18068000:18168000 20:14000000:14350000 30:10100000:10150000 40:7000000:7300000 60:5250000:5450000 80:3500000:4000000 160:1800000:2000000"

		for RANGE in $FREQ_RANGES; do
			BAND=$(printf "%s" "$RANGE" | cut -d: -f1)
			FREQ_LOW=$(printf "%s" "$RANGE" | cut -d: -f2)
			FREQ_HIGH=$(printf "%s" "$RANGE" | cut -d: -f3)

			COUNT=$(pskreporter_count_band "$PSK_RAW" "$FREQ_LOW" "$FREQ_HIGH")

			if [ "$COUNT" -ge 50 ]; then
				COLOR="${GREEN}"
			elif [ "$COUNT" -ge 10 ]; then
				COLOR="${YELLOW}"
			else
				COLOR="${DIM}"
			fi

			# shellcheck disable=SC2059
			printf "  %5s ${COLOR}%4d spots${RESET}\n" "${BAND}m" "$COUNT"
		done
	fi

	#
	# DXWatch
	#

	# shellcheck disable=SC2059
	printf "\n  ${DIM}── DX Cluster (recent spots via DXWatch) ──${RESET}\n"

	local DX_SPOTS
	DX_SPOTS=$(dxwatch_spots 200)

	if [ -z "$DX_SPOTS" ]; then
		print_dim "DXWatch data unavailable"
	else
		local BAND_CODES="10:42 12:37 15:32 17:27 20:22 30:17 40:12 60:9 80:7 160:2"

		for BC in $BAND_CODES; do
			BAND=$(printf "%s" "$BC" | cut -d: -f1)
			BAND_CODE=$(printf "%s" "$BC" | cut -d: -f2)

			COUNT=$(dxwatch_count_band "$DX_SPOTS" "$BAND_CODE")

			if [ "$COUNT" -ge 10 ]; then
				COLOR="${GREEN}"
			elif [ "$COUNT" -ge 3 ]; then
				COLOR="${YELLOW}"
			else
				COLOR="${DIM}"
			fi

			# shellcheck disable=SC2059
			printf "  %5s ${COLOR}%4d spots${RESET}\n" "${BAND}m" "$COUNT"
		done
	fi

	printf "\n"
	field "Live maps" "wspr.rocks | pskreporter.info | dxwatch.com"
}

#
# Parse command-line options
#

parse_options() {
	local OPT

	if [ $# -eq 0 ]; then
		#
		# No options given — show all
		#
		
		SHOW_TIME=1
		SHOW_GEOMAG=1
		SHOW_NOAA_SCALES=1
		SHOW_SOLAR_INDICES=1
		SHOW_SOLAR_WIND=1
		SHOW_HF_BANDS=1
		SHOW_IONOSONDE=1
		SHOW_ASSESSMENT=1
		return
	fi

	while getopts "AUGNIWHSPQt:r:l:w:dkvh" OPT; do
		case "$OPT" in
			A)
				SHOW_TIME=1
				SHOW_GEOMAG=1
				SHOW_NOAA_SCALES=1
				SHOW_SOLAR_INDICES=1
				SHOW_SOLAR_WIND=1
				SHOW_HF_BANDS=1
				SHOW_IONOSONDE=1
				SHOW_SPOTS=1
				SHOW_ASSESSMENT=1
				;;
			U) SHOW_TIME=1 ;;
			G) SHOW_GEOMAG=1 ;;
			N) SHOW_NOAA_SCALES=1 ;;
			I) SHOW_SOLAR_INDICES=1 ;;
			W) SHOW_SOLAR_WIND=1 ;;
			H) SHOW_HF_BANDS=1 ;;
			S) SHOW_IONOSONDE=1 ;;
			P) SHOW_SPOTS=1 ;;
			Q) SHOW_ASSESSMENT=1 ;;
			t) TX_PREFIX="$OPTARG" ;;
			r) RX_PREFIX="$OPTARG" ;;
			l) LOCATOR="$OPTARG" ;;
			w) EXPORT_WSPR="$OPTARG" ;;
			d) EXPORT_DXWATCH=1 ;;
			k) EXPORT_PSK=1 ;;
			v) VERBOSE=1 ;;
			h)
				usage
				exit 0
				;;
			*)
				usage >&2
				exit 1
				;;
		esac
	done
}

#
# Main
#

main() {
	parse_options "$@"

	#
	# TSV export modes — output raw data and exit
	#

	if [ -n "$EXPORT_WSPR" ]; then
		export_wspr_tsv "$EXPORT_WSPR" "$TX_PREFIX" "$RX_PREFIX"
		exit 0
	fi

	if [ "$EXPORT_DXWATCH" -eq 1 ]; then
		export_dxwatch_tsv
		exit 0
	fi

	if [ "$EXPORT_PSK" -eq 1 ]; then
		export_pskreporter_tsv
		exit 0
	fi

	#
	# Normal display mode
	#

	# shellcheck disable=SC2059
	printf "${BOLD}HF Propagation & Solar Weather${RESET}  v%s\n" "$VERSION"
	# shellcheck disable=SC2059
	printf "${DIM}Data: NOAA SWPC, N0NBH, GIRO, WSPR, PSKReporter, DXWatch${RESET}\n"

	[ "$SHOW_TIME" -eq 1 ] && show_time
	[ "$SHOW_GEOMAG" -eq 1 ] && show_kp
	[ "$SHOW_NOAA_SCALES" -eq 1 ] && show_scales
	[ "$SHOW_SOLAR_INDICES" -eq 1 ] && show_sfi
	[ "$SHOW_SOLAR_WIND" -eq 1 ] && show_solar_wind
	[ "$SHOW_HF_BANDS" -eq 1 ] && show_n0nbh_bands
	[ "$SHOW_IONOSONDE" -eq 1 ] && show_ionosonde
	[ "$SHOW_SPOTS" -eq 1 ] && show_spots
	[ "$SHOW_ASSESSMENT" -eq 1 ] && show_assessment

	# shellcheck disable=SC2059
	printf "${DIM}---${RESET}\n"
	# shellcheck disable=SC2059
	printf "${DIM}Sources: swpc.noaa.gov | hamqsl.com | lgdc.uml.edu | wsprnet.org | pskreporter.info | dxwatch.com${RESET}\n"
}

main "$@"
