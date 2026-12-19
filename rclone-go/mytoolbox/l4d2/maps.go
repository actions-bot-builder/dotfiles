package l4d2

import "strings"

func MapDisplayName(mapName string) string {
	trimmed := strings.TrimSpace(mapName)
	if trimmed == "" {
		return ""
	}
	switch strings.ToLower(trimmed) {
	case "c1m1_hotel":
		return "Dead Center (Hotel)"
	case "c1m2_streets":
		return "Dead Center (Streets)"
	case "c1m3_mall":
		return "Dead Center (Mall)"
	case "c1m4_atrium":
		return "Dead Center (Atrium)"

	case "c2m1_highway":
		return "Dark Carnival (Highway)"
	case "c2m2_fairgrounds":
		return "Dark Carnival (Fairgrounds)"
	case "c2m3_coaster":
		return "Dark Carnival (Coaster)"
	case "c2m4_barns":
		return "Dark Carnival (Barns)"
	case "c2m5_concert":
		return "Dark Carnival (Concert)"

	case "c3m1_plankcountry":
		return "Swamp Fever (Plank Country)"
	case "c3m2_swamp":
		return "Swamp Fever (Swamp)"
	case "c3m3_shantytown":
		return "Swamp Fever (Shantytown)"
	case "c3m4_plantation":
		return "Swamp Fever (Plantation)"

	case "c4m1_milltown_a":
		return "Hard Rain (Milltown)"
	case "c4m2_sugarmill_a":
		return "Hard Rain (Sugar Mill)"
	case "c4m3_sugarmill_b":
		return "Hard Rain (Mill Escape)"
	case "c4m4_milltown_b":
		return "Hard Rain (Return to Town)"
	case "c4m5_milltown_escape":
		return "Hard Rain (Town Escape)"

	case "c5m1_waterfront":
		return "The Parish (Waterfront)"
	case "c5m2_park":
		return "The Parish (Park)"
	case "c5m3_cemetery":
		return "The Parish (Cemetery)"
	case "c5m4_quarter":
		return "The Parish (Quarter)"
	case "c5m5_bridge":
		return "The Parish (Bridge)"

	case "c6m1_riverbank":
		return "The Passing (Riverbank)"
	case "c6m2_bedlam":
		return "The Passing (Underground)"
	case "c6m3_port":
		return "The Passing (Port)"

	case "c7m1_docks":
		return "The Sacrifice (Docks)"
	case "c7m2_barge":
		return "The Sacrifice (Barge)"
	case "c7m3_port":
		return "The Sacrifice (Port)"

	case "c8m1_apartment":
		return "No Mercy (Apartments)"
	case "c8m2_subway":
		return "No Mercy (Subway)"
	case "c8m3_sewers":
		return "No Mercy (Sewers)"
	case "c8m4_interior":
		return "No Mercy (Hospital)"
	case "c8m5_rooftop":
		return "No Mercy (Rooftop)"

	case "c9m1_alleys":
		return "Crash Course (Alleys)"
	case "c9m2_lots":
		return "Crash Course (Truck Depot)"

	case "c10m1_caves":
		return "Death Toll (Turnpike)"
	case "c10m2_drainage":
		return "Death Toll (Drains)"
	case "c10m3_ranchhouse":
		return "Death Toll (Church)"
	case "c10m4_mainstreet":
		return "Death Toll (Town)"
	case "c10m5_houseboat":
		return "Death Toll (Boathouse)"

	case "c11m1_greenhouse":
		return "Dead Air (Greenhouse)"
	case "c11m2_offices":
		return "Dead Air (Crane)"
	case "c11m3_garage":
		return "Dead Air (Construction Site)"
	case "c11m4_terminal":
		return "Dead Air (Terminal)"
	case "c11m5_runway":
		return "Dead Air (Runway)"

	case "c12m1_hilltop":
		return "Blood Harvest (Woods)"
	case "c12m2_traintunnel":
		return "Blood Harvest (Tunnel)"
	case "c12m3_bridge":
		return "Blood Harvest (Bridge)"
	case "c12m4_barn":
		return "Blood Harvest (Train Station)"
	case "c12m5_cornfield":
		return "Blood Harvest (Farmhouse)"

	case "c13m1_alpinecreek":
		return "Cold Stream (Alpine Creek)"
	case "c13m2_southpinestream":
		return "Cold Stream (South Pine Stream)"
	case "c13m3_memorialbridge":
		return "Cold Stream (Memorial Bridge)"
	case "c13m4_cutthroatcreek":
		return "Cold Stream (Cut-throat Creek)"

	case "c14m1_junkyard":
		return "The Last Stand (Junkyard)"
	case "c14m2_lighthouse":
		return "The Last Stand (Lighthouse)"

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

func compareMapNames(left, right string) int {
	a, b := []byte(strings.ToLower(left)), []byte(strings.ToLower(right))
	i, j := 0, 0
	for i < len(a) && j < len(b) {
		if isDigit(a[i]) && isDigit(b[j]) {
			aEnd, bEnd := i, j
			for aEnd < len(a) && isDigit(a[aEnd]) {
				aEnd++
			}
			for bEnd < len(b) && isDigit(b[bEnd]) {
				bEnd++
			}
			aNumber, bNumber := i, j
			for aNumber < aEnd-1 && a[aNumber] == '0' {
				aNumber++
			}
			for bNumber < bEnd-1 && b[bNumber] == '0' {
				bNumber++
			}
			if aLength, bLength := aEnd-aNumber, bEnd-bNumber; aLength != bLength {
				return aLength - bLength
			}
			if order := strings.Compare(string(a[aNumber:aEnd]), string(b[bNumber:bEnd])); order != 0 {
				return order
			}
			i, j = aEnd, bEnd
			continue
		}
		if a[i] != b[j] {
			return int(a[i]) - int(b[j])
		}
		i++
		j++
	}
	return (len(a) - i) - (len(b) - j)
}

func isDigit(b byte) bool {
	return b >= '0' && b <= '9'
}
