// L4D2 map name normalization and display helpers.

package l4d2

import "strings"

func MapDisplayName(mapName string) string {
	trimmed := strings.TrimSpace(mapName)
	if trimmed == "" {
		return ""
	}
	switch strings.ToLower(trimmed) {
	case "c1m1_hotel":
		return "Dead Center (1/4)"
	case "c1m2_streets":
		return "Dead Center (2/4)"
	case "c1m3_mall":
		return "Dead Center (3/4)"
	case "c1m4_atrium":
		return "Dead Center (4/4)"

	case "c2m1_highway":
		return "Dark Carnival (1/5)"
	case "c2m2_fairgrounds":
		return "Dark Carnival (2/5)"
	case "c2m3_coaster":
		return "Dark Carnival (3/5)"
	case "c2m4_barns":
		return "Dark Carnival (4/5)"
	case "c2m5_concert":
		return "Dark Carnival (5/5)"

	case "c3m1_plankcountry":
		return "Swamp Fever (1/4)"
	case "c3m2_swamp":
		return "Swamp Fever (2/4)"
	case "c3m3_shantytown":
		return "Swamp Fever (3/4)"
	case "c3m4_plantation":
		return "Swamp Fever (4/4)"

	case "c4m1_milltown_a":
		return "Hard Rain (1/5)"
	case "c4m2_sugarmill_a":
		return "Hard Rain (2/5)"
	case "c4m3_sugarmill_b":
		return "Hard Rain (3/5)"
	case "c4m4_milltown_b":
		return "Hard Rain (4/5)"
	case "c4m5_milltown_escape":
		return "Hard Rain (5/5)"

	case "c5m1_waterfront":
		return "The Parish (1/5)"
	case "c5m2_park":
		return "The Parish (2/5)"
	case "c5m3_cemetery":
		return "The Parish (3/5)"
	case "c5m4_quarter":
		return "The Parish (4/5)"
	case "c5m5_bridge":
		return "The Parish (5/5)"

	case "c6m1_riverbank":
		return "The Passing (1/3)"
	case "c6m2_bedlam":
		return "The Passing (2/3)"
	case "c6m3_port":
		return "The Passing (3/3)"

	case "c7m1_docks":
		return "The Sacrifice (1/3)"
	case "c7m2_barge":
		return "The Sacrifice (2/3)"
	case "c7m3_port":
		return "The Sacrifice (3/3)"

	case "c8m1_apartment":
		return "No Mercy (1/5)"
	case "c8m2_subway":
		return "No Mercy (2/5)"
	case "c8m3_sewers":
		return "No Mercy (3/5)"
	case "c8m4_interior":
		return "No Mercy (4/5)"
	case "c8m5_rooftop":
		return "No Mercy (5/5)"

	case "c9m1_alleys":
		return "Crash Course (1/2)"
	case "c9m2_lots":
		return "Crash Course (2/2)"

	case "c10m1_caves":
		return "Death Toll (1/5)"
	case "c10m2_drainage":
		return "Death Toll (2/5)"
	case "c10m3_ranchhouse":
		return "Death Toll (3/5)"
	case "c10m4_mainstreet":
		return "Death Toll (4/5)"
	case "c10m5_houseboat":
		return "Death Toll (5/5)"

	case "c11m1_greenhouse":
		return "Dead Air (1/5)"
	case "c11m2_offices":
		return "Dead Air (2/5)"
	case "c11m3_garage":
		return "Dead Air (3/5)"
	case "c11m4_terminal":
		return "Dead Air (4/5)"
	case "c11m5_runway":
		return "Dead Air (5/5)"

	case "c12m1_hilltop":
		return "Blood Harvest (1/5)"
	case "c12m2_traintunnel":
		return "Blood Harvest (2/5)"
	case "c12m3_bridge":
		return "Blood Harvest (3/5)"
	case "c12m4_barn":
		return "Blood Harvest (4/5)"
	case "c12m5_cornfield":
		return "Blood Harvest (5/5)"

	case "c13m1_alpinecreek":
		return "Cold Stream (1/4)"
	case "c13m2_southpinestream":
		return "Cold Stream (2/4)"
	case "c13m3_memorialbridge":
		return "Cold Stream (3/4)"
	case "c13m4_cutthroatcreek":
		return "Cold Stream (4/4)"

	case "c14m1_junkyard":
		return "The Last Stand (1/2)"
	case "c14m2_lighthouse":
		return "The Last Stand (2/2)"

	default:
		return trimmed
	}
}

func IsCustomMap(mapName string) bool {
	if mapName == "" {
		return false
	}
	lower := strings.ToLower(mapName)
	isAlpine := strings.Contains(lower, "c13m") || strings.Contains(lower, "southpine")
	isCustom := mapName[0] != 'c' || (len(mapName) < 2 || !isDigit(mapName[1]))
	return isAlpine || isCustom
}

// IsMappedMap reports whether the map has a display-name entry above. These
// are the regular campaign maps; anything else is a custom map for the widget.
func IsMappedMap(mapName string) bool {
	trimmed := strings.TrimSpace(mapName)
	return trimmed != "" && MapDisplayName(trimmed) != trimmed
}

func isDigit(b byte) bool {
	return b >= '0' && b <= '9'
}
