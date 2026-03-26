#!/usr/bin/env bash
set -euo pipefail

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

readonly VERSION="1.1.0"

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

readonly CURL_OPTS="--silent --fail --max-time 10"
readonly BOLD=$'\033[1m'
readonly DIM=$'\033[2m'
readonly GREEN=$'\033[32m'
readonly YELLOW=$'\033[33m'
readonly RED=$'\033[31m'
readonly CYAN=$'\033[36m'
readonly RESET=$'\033[0m'

#
# Print a section header
#

section() {
	printf '\n%s%s=== %s ===%s\n' "$BOLD" "$CYAN" "$1" "$RESET"
}

#
# Print a labeled value
#

field() {
	printf '  %s%-22s%s %s\n' "$BOLD" "$1:" "$RESET" "$2"
}

#
# Fetch a URL, return raw text; empty string on failure
#

fetch() {
	# shellcheck disable=SC2086
	curl ${CURL_OPTS} "$1" 2>/dev/null || printf ""
}

#
# Extract the last record from a NOAA array-of-arrays JSON blob.
# These arrive as a single line: [["hdr",...],["2026-...",...],...,["2026-...",...]]
# We split on ],[ so each record becomes its own awk record, then grab the last.
#

noaa_last_record() {
	awk -v RS='\\],\\[' '{last=$0} END{print last}'
}

#
# Extract the Nth quoted field from a ],[ -split record.
# Field 1 = first quoted value, field 2 = second, etc.
#

quoted_field() {
	local N="$1"
	awk -F'"' -v n="$N" '{c=0; for(i=2;i<=NF;i+=2){c++; if(c==n){print $i; exit}}}'
}

#
# Colorize a Kp value: <=3 green, 4-5 yellow, >=6 red
#

color_kp() {
	local KP="$1"
	local KP_INT
	KP_INT=$(printf "%.0f" "$KP" 2>/dev/null || printf "0")
	if [ "$KP_INT" -le 3 ]; then
		printf '%s%s%s' "$GREEN" "$KP" "$RESET"
	elif [ "$KP_INT" -le 5 ]; then
		printf '%s%s%s' "$YELLOW" "$KP" "$RESET"
	else
		printf '%s%s%s' "$RED" "$KP" "$RESET"
	fi
}

#
# Colorize band condition text (Good/Fair/Poor)
#

color_band() {
	case "$1" in
		Good)	printf '%s%s%s' "$GREEN" "$1" "$RESET" ;;
		Fair)	printf '%s%s%s' "$YELLOW" "$1" "$RESET" ;;
		Poor)	printf '%s%s%s' "$RED" "$1" "$RESET" ;;
		*)	printf '%s' "$1" ;;
	esac
}

#
# Display UTC time
#

show_time() {
	section "UTC Time"
	printf "  %s\n" "$(date -u '+%Y-%m-%d %H:%M:%S UTC')"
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
		printf '  %sFailed to fetch Kp data%s\n' "$RED" "$RESET"
		return
	fi

	local LAST
	LAST=$(printf "%s" "$DATA" | noaa_last_record)

	local KP_TIME KP_VAL A_VAL
	KP_TIME=$(printf "%s" "$LAST" | quoted_field 1)
	KP_VAL=$(printf "%s" "$LAST" | quoted_field 2)
	A_VAL=$(printf "%s" "$LAST" | quoted_field 3)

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
		printf '  %sFailed to fetch NOAA scales%s\n' "$RED" "$RESET"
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
			printf '%s%s0 — none%s' "$GREEN" "$PREFIX" "$RESET"
		elif [ "$SCALE" -le 2 ] 2>/dev/null; then
			printf '%s%s%s — %s%s' "$YELLOW" "$PREFIX" "$SCALE" "$TEXT" "$RESET"
		else
			printf '%s%s%s — %s%s' "$RED" "$PREFIX" "$SCALE" "$TEXT" "$RESET"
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
	else
		field "Yesterday" "${DIM}quiet${RESET}"
	fi
}

#
# Fetch and display solar flux index (SFI / 10.7cm) and sunspot number
# f107_cm_flux.json: array of {"time_tag":"...","flux":"..."}
# sunspot_report.json: array of {"time_tag":"...","ssn":"...","area":"...", ...}
#

show_sfi() {
	section "Solar Indices"

	local DATA
	DATA=$(fetch "$URL_FLUX")
	if [ -z "$DATA" ]; then
		printf '  %sFailed to fetch SFI data%s\n' "$RED" "$RESET"
		return
	fi
	
	#
	# Last flux value — flux is an unquoted number (possibly scientific notation)
	# Format: {"time_tag":"2026-...","frequency":2800,"flux":1.23e+002,...}
	#

	local SFI SFI_TIME
	SFI=$(printf "%s" "$DATA" | awk -v RS=',' '
		/"flux":/ { gsub(/.*"flux":/, ""); gsub(/[^0-9eE.+-]/, ""); v=$0 }
		END { if(v+0 != 0) printf "%.0f", v+0; else print v }
	')
	SFI_TIME=$(printf "%s" "$DATA" | awk -F'"' '/"time_tag"/{v=$4} END{print v}')

	field "Solar Flux (SFI)" "${SFI} sfu"
	field "SFI date" "$SFI_TIME"

	#
	# Sunspot number
	#
	
	local SSDATA SSN
	SSDATA=$(fetch "$URL_SUNSPOT")
	if [ -n "$SSDATA" ]; then
		SSN=$(printf "%s" "$SSDATA" | awk -v RS=',' '
			/"ssn":/ { gsub(/.*"ssn":/, ""); gsub(/[^0-9eE.+-]/, ""); v=$0 }
			END { if(v+0 != 0) printf "%.0f", v+0; else print v }
		')
		if [ -n "$SSN" ]; then
			field "Sunspot number (SSN)" "$SSN"
		fi
	fi
}

#
# Fetch and display solar wind speed, density, Bt, Bz
# plasma JSON: [["time_tag","density","speed","temperature"],["2026-...","0.52","904.9","48842"],...]
# mag JSON:    [["time_tag","bx_gsm","by_gsm","bz_gsm","lon_gsm","lat_gsm","bt"],["2026-...",...],...]
#

show_solar_wind() {
	section "Solar Wind"

	#
	# --- Plasma: speed (field 3), density (field 2) ---
	#
	
	local PLASMA LAST_P SPEED DENSITY
	PLASMA=$(fetch "$URL_PLASMA")
	if [ -n "$PLASMA" ]; then
		LAST_P=$(printf "%s" "$PLASMA" | noaa_last_record)
		DENSITY=$(printf "%s" "$LAST_P" | quoted_field 2)
		SPEED=$(printf "%s" "$LAST_P" | quoted_field 3)
		field "Speed" "${SPEED} km/s"
		field "Density" "${DENSITY} p/cm³"
	else
		printf '  %sFailed to fetch solar wind plasma%s\n' "$RED" "$RESET"
	fi

	#
	# --- Mag: bz_gsm (field 4), bt (field 7) ---
	#
	
	local MAG LAST_M BZ BT
	MAG=$(fetch "$URL_MAG")
	if [ -n "$MAG" ]; then
		LAST_M=$(printf "%s" "$MAG" | noaa_last_record)
		BZ=$(printf "%s" "$LAST_M" | quoted_field 4)
		BT=$(printf "%s" "$LAST_M" | quoted_field 7)

		local BZ_FLOAT BZ_COLOR
		BZ_FLOAT=$(printf "%s" "$BZ" | awk '{print $1+0}')

		if awk "BEGIN{exit !(${BZ_FLOAT} < -5)}"; then
			BZ_COLOR="${RED}${BZ} nT${RESET} (southward — storm risk)"
		elif awk "BEGIN{exit !(${BZ_FLOAT} < 0)}"; then
			BZ_COLOR="${YELLOW}${BZ} nT${RESET} (slightly southward)"
		else
			BZ_COLOR="${GREEN}${BZ} nT${RESET} (northward — quiet)"
		fi

		field "Bt (total)" "${BT} nT"
		field "Bz (north-south)" "$BZ_COLOR"
	else
		printf '  %sFailed to fetch solar wind mag%s\n' "$RED" "$RESET"
	fi
}

#
# Fetch N0NBH XML and extract HF band conditions.
# Falls back to a rough SFI/Kp estimate if N0NBH is unreachable.
#

show_n0nbh_bands() {
	section "HF Band Conditions (N0NBH)"

	local XML
	# shellcheck disable=SC2086
	XML=$(curl ${CURL_OPTS} \
		-H "User-Agent: Mozilla/5.0" \
		-H "Accept: application/xml,text/xml,*/*" \
		"$URL_N0NBH" 2>/dev/null || printf "")

	if [ -z "$XML" ] || printf "%s" "$XML" | grep -qi "redirect\|javascript"; then
		printf '  %sN0NBH feed unavailable (JS redirect); showing estimate from NOAA data.%s\n' "$DIM" "$RESET"
		show_band_estimate
		return
	fi

	#
	# Extract <band name="..." time="...">Good|Fair|Poor</band> entries
	# N0NBH XML uses gawk-compatible match(); try simple sed fallback too
	#
	
	local BANDS
	BANDS=$(printf "%s" "$XML" | awk '
		/<band / {
			match($0, /name="([^"]*)"/, n)
			match($0, /time="([^"]*)"/, t)
			match($0, />([^<]*)</, v)
			if(n[1] && t[1] && v[1]) printf "%s|%s|%s\n", n[1], t[1], v[1]
		}
	' 2>/dev/null)

	if [ -z "$BANDS" ]; then
		# Fallback: sed-based extraction
		BANDS=$(printf "%s" "$XML" | sed -n 's/.*<band[^>]*name="\([^"]*\)"[^>]*time="\([^"]*\)"[^>]*>\([^<]*\)<\/band>.*/\1|\2|\3/p')
	fi

	if [ -z "$BANDS" ]; then
		printf '  %sCould not parse N0NBH band data; showing estimate.%s\n' "$DIM" "$RESET"
		show_band_estimate
		return
	fi
	
	#
	# Extract raw indices from N0NBH if available
	#
	
	local N0NBH_SFI N0NBH_A N0NBH_K N0NBH_SN N0NBH_XRAY
	N0NBH_SFI=$(printf "%s" "$XML" | sed -n 's/.*<solarflux>\([^<]*\)<\/solarflux>.*/\1/p')
	N0NBH_A=$(printf "%s" "$XML" | sed -n 's/.*<aindex>\([^<]*\)<\/aindex>.*/\1/p')
	N0NBH_K=$(printf "%s" "$XML" | sed -n 's/.*<kindex>\([^<]*\)<\/kindex>.*/\1/p')
	N0NBH_SN=$(printf "%s" "$XML" | sed -n 's/.*<sunspots>\([^<]*\)<\/sunspots>.*/\1/p')
	N0NBH_XRAY=$(printf "%s" "$XML" | sed -n 's/.*<xray>\([^<]*\)<\/xray>.*/\1/p')

	if [ -n "$N0NBH_SFI" ]; then
		printf '\n  %sN0NBH indices: SFI=%s  A=%s  K=%s  SN=%s  X-ray=%s%s\n\n' \
			"$DIM" "$N0NBH_SFI" "$N0NBH_A" "$N0NBH_K" "$N0NBH_SN" "$N0NBH_XRAY" "$RESET"
	fi

	#
	# Collect day/night per band into associative-like output
	# Sort so bands appear in order, then print table
	#
	
	printf '  %s%-14s %-10s %-10s%s\n' "$BOLD" "Band" "Day" "Night" "$RESET"
	printf "  %-14s %-10s %-10s\n" "--------------" "----------" "----------"

	printf "%s\n" "$BANDS" | sort | awk -F'|' '
		function cb(c) {
			if(c=="Good") return "\033[32m" c "\033[0m"
			if(c=="Fair") return "\033[33m" c "\033[0m"
			if(c=="Poor") return "\033[31m" c "\033[0m"
			return c
		}
		{
			band=$1; time=$2; cond=$3
			if(time=="day") day[band]=cond
			if(time=="night") night[band]=cond
			if(!(band in seen)) { order[++n]=band; seen[band]=1 }
		}
		END {
			for(i=1;i<=n;i++) {
				b=order[i]
				printf "  %-14s %-10s %-10s\n", b, cb(day[b]), cb(night[b])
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
	KP_VAL=$(printf "%s" "$DATA" | noaa_last_record | quoted_field 2)

	DATA=$(fetch "$URL_FLUX")
	SFI_VAL=$(printf "%s" "$DATA" | awk -v RS=',' '
		/"flux":/ { gsub(/.*"flux":/, ""); gsub(/[^0-9eE.+-]/, ""); v=$0 }
		END { if(v+0 != 0) printf "%.0f", v+0; else print v }
	')

	if [ -z "$KP_VAL" ] || [ -z "$SFI_VAL" ]; then
		printf '  %sInsufficient data for band estimate%s\n' "$RED" "$RESET"
		return
	fi

	local KP_INT SFI_INT
	KP_INT=$(printf "%.0f" "$KP_VAL")
	SFI_INT=$(printf "%.0f" "$SFI_VAL")

	printf '\n  %sRough estimate based on SFI=%s, Kp=%s%s\n\n' "$DIM" "$SFI_INT" "$KP_VAL" "$RESET"
	printf '  %s%-14s %-12s%s\n' "$BOLD" "Band" "Estimate" "$RESET"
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
		printf '  %sGIRO data unavailable%s\n' "$DIM" "$RESET"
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
		printf '  %sNo recent Dourbes data available%s\n' "$DIM" "$RESET"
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
	KP_VAL=$(printf "%s" "$DATA" | noaa_last_record | quoted_field 2)

	local FLUX_DATA SFI_VAL
	FLUX_DATA=$(fetch "$URL_FLUX")
	SFI_VAL=$(printf "%s" "$FLUX_DATA" | awk -v RS=',' '
		/"flux":/ { gsub(/.*"flux":/, ""); gsub(/[^0-9eE.+-]/, ""); v=$0 }
		END { if(v+0 != 0) printf "%.0f", v+0; else print v }
	')

	if [ -z "$KP_VAL" ] || [ -z "$SFI_VAL" ]; then
		printf '  %sInsufficient data for assessment%s\n' "$DIM" "$RESET"
		return
	fi

	local KP_INT SFI_INT
	KP_INT=$(printf "%.0f" "$KP_VAL")
	SFI_INT=$(printf "%.0f" "$SFI_VAL")

	printf "\n"

	if [ "$KP_INT" -ge 7 ]; then
		printf '  %sSevere geomagnetic storm — HF propagation severely degraded%s\n' "$RED" "$RESET"
		printf '  %sExpect blackout on many bands, polar paths unusable%s\n' "$RED" "$RESET"
	elif [ "$KP_INT" -ge 5 ]; then
		printf '  %sGeomagnetic storm — HF propagation degraded%s\n' "$YELLOW" "$RESET"
		printf '  %sHigh-latitude and polar paths likely affected%s\n' "$YELLOW" "$RESET"
		printf '  %sLower bands (40-80m) may still work for shorter paths%s\n' "$YELLOW" "$RESET"
	elif [ "$KP_INT" -ge 4 ]; then
		printf '  %sUnsettled conditions — some degradation possible%s\n' "$YELLOW" "$RESET"
		if [ "$SFI_INT" -ge 120 ]; then
			printf "  Good SFI (%s) — higher bands should still open\n" "$SFI_INT"
		fi
	else
		if [ "$SFI_INT" -ge 150 ]; then
			printf '  %sExcellent conditions — high SFI (%s) and quiet geomagnetic (Kp %s)%s\n' "$GREEN" "$SFI_INT" "$KP_VAL" "$RESET"
			printf '  %sAll bands potentially open, expect good DX on 10-20m%s\n' "$GREEN" "$RESET"
		elif [ "$SFI_INT" -ge 100 ]; then
			printf '  %sGood conditions — decent SFI (%s), quiet geomagnetic (Kp %s)%s\n' "$GREEN" "$SFI_INT" "$KP_VAL" "$RESET"
			printf '  %s20m reliable, 15-17m likely open daytime, 10m possible%s\n' "$GREEN" "$RESET"
		else
			printf '  %sQuiet conditions — low SFI (%s), quiet geomagnetic (Kp %s)%s\n' "$YELLOW" "$SFI_INT" "$KP_VAL" "$RESET"
			printf '  %sStick to 20-40m for best results, higher bands unlikely%s\n' "$YELLOW" "$RESET"
		fi
	fi

	printf "\n"
}

#
# Main
#

main() {
	printf '%sHF Propagation & Solar Weather%s  v%s\n' "$BOLD" "$RESET" "$VERSION"
	printf '%sData: NOAA SWPC, N0NBH, GIRO/Dourbes%s\n' "$DIM" "$RESET"

	show_time
	show_kp
	show_scales
	show_sfi
	show_solar_wind
	show_n0nbh_bands
	show_ionosonde
	show_assessment

	printf '%s---%s\n' "$DIM" "$RESET"
	printf '%sSources: services.swpc.noaa.gov | hamqsl.com | lgdc.uml.edu | digisonde.oma.be%s\n' "$DIM" "$RESET"
}

main "$@"
