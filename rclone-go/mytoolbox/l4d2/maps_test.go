package l4d2

import "testing"

func TestMapDisplayNameKnownMaps(t *testing.T) {
	cases := []struct {
		mapName  string
		expected string
	}{
		{"c1m1_hotel", "Dead Center (Hotel)"},
		{"c1m2_streets", "Dead Center (Streets)"},
		{"c1m3_mall", "Dead Center (Mall)"},
		{"c1m4_atrium", "Dead Center (Atrium)"},

		{"c2m1_highway", "Dark Carnival (Highway)"},
		{"c2m2_fairgrounds", "Dark Carnival (Fairgrounds)"},
		{"c2m3_coaster", "Dark Carnival (Coaster)"},
		{"c2m4_barns", "Dark Carnival (Barns)"},
		{"c2m5_concert", "Dark Carnival (Concert)"},

		{"c3m1_plankcountry", "Swamp Fever (Plank Country)"},
		{"c3m2_swamp", "Swamp Fever (Swamp)"},
		{"c3m3_shantytown", "Swamp Fever (Shantytown)"},
		{"c3m4_plantation", "Swamp Fever (Plantation)"},

		{"c4m1_milltown_a", "Hard Rain (Milltown)"},
		{"c4m2_sugarmill_a", "Hard Rain (Sugar Mill)"},
		{"c4m3_sugarmill_b", "Hard Rain (Mill Escape)"},
		{"c4m4_milltown_b", "Hard Rain (Return to Town)"},
		{"c4m5_milltown_escape", "Hard Rain (Town Escape)"},

		{"c5m1_waterfront", "The Parish (Waterfront)"},
		{"c5m2_park", "The Parish (Park)"},
		{"c5m3_cemetery", "The Parish (Cemetery)"},
		{"c5m4_quarter", "The Parish (Quarter)"},
		{"c5m5_bridge", "The Parish (Bridge)"},

		{"c6m1_riverbank", "The Passing (Riverbank)"},
		{"c6m2_bedlam", "The Passing (Underground)"},
		{"c6m3_port", "The Passing (Port)"},

		{"c7m1_docks", "The Sacrifice (Docks)"},
		{"c7m2_barge", "The Sacrifice (Barge)"},
		{"c7m3_port", "The Sacrifice (Port)"},

		{"c8m1_apartment", "No Mercy (Apartments)"},
		{"c8m2_subway", "No Mercy (Subway)"},
		{"c8m3_sewers", "No Mercy (Sewers)"},
		{"c8m4_interior", "No Mercy (Hospital)"},
		{"c8m5_rooftop", "No Mercy (Rooftop)"},

		{"c9m1_alleys", "Crash Course (Alleys)"},
		{"c9m2_lots", "Crash Course (Truck Depot)"},

		{"c10m1_caves", "Death Toll (Turnpike)"},
		{"c10m2_drainage", "Death Toll (Drains)"},
		{"c10m3_ranchhouse", "Death Toll (Church)"},
		{"c10m4_mainstreet", "Death Toll (Town)"},
		{"c10m5_houseboat", "Death Toll (Boathouse)"},

		{"c11m1_greenhouse", "Dead Air (Greenhouse)"},
		{"c11m2_offices", "Dead Air (Crane)"},
		{"c11m3_garage", "Dead Air (Construction Site)"},
		{"c11m4_terminal", "Dead Air (Terminal)"},
		{"c11m5_runway", "Dead Air (Runway)"},

		{"c12m1_hilltop", "Blood Harvest (Woods)"},
		{"c12m2_traintunnel", "Blood Harvest (Tunnel)"},
		{"c12m3_bridge", "Blood Harvest (Bridge)"},
		{"c12m4_barn", "Blood Harvest (Train Station)"},
		{"c12m5_cornfield", "Blood Harvest (Farmhouse)"},

		{"c13m1_alpinecreek", "Cold Stream (Alpine Creek)"},
		{"c13m2_southpinestream", "Cold Stream (South Pine Stream)"},
		{"c13m3_memorialbridge", "Cold Stream (Memorial Bridge)"},
		{"c13m4_cutthroatcreek", "Cold Stream (Cut-throat Creek)"},

		{"c14m1_junkyard", "The Last Stand (Junkyard)"},
		{"c14m2_lighthouse", "The Last Stand (Lighthouse)"},
	}

	if len(cases) != 57 {
		t.Fatalf("expected 57 official map cases, got %d", len(cases))
	}

	for _, tc := range cases {
		if got := MapDisplayName(tc.mapName); got != tc.expected {
			t.Errorf("MapDisplayName(%q) = %q, want %q", tc.mapName, got, tc.expected)
		}
	}
}

func TestMapDisplayNameNormalizesCaseAndPreservesUnknown(t *testing.T) {
	cases := []struct {
		mapName  string
		expected string
	}{
		{"C1M1_HOTEL", "Dead Center (Hotel)"},
		{"  c8m1_apartment  ", "No Mercy (Apartments)"},
		{"uf1_rooftops", "uf1_rooftops"},
		{"  uf1_rooftops  ", "uf1_rooftops"},
		{"UF1_Rooftops", "UF1_Rooftops"},
		{"c13m1_southpine", "c13m1_southpine"},
		{"", ""},
		{"   ", ""},
	}

	for _, tc := range cases {
		if got := MapDisplayName(tc.mapName); got != tc.expected {
			t.Errorf("MapDisplayName(%q) = %q, want %q", tc.mapName, got, tc.expected)
		}
	}
}

func TestIsMappedMapSeparatesRegularCampaignsFromCustomMaps(t *testing.T) {
	for _, tc := range []struct {
		mapName string
		want    bool
	}{
		{mapName: "c1m1_hotel", want: true},
		{mapName: "C2M4_BARNS", want: true},
		{mapName: " c14m2_lighthouse ", want: true},
		{mapName: "uf1_rooftops", want: false},
		{mapName: "c13m1_southpine", want: false},
		{mapName: "", want: false},
	} {
		if got := IsMappedMap(tc.mapName); got != tc.want {
			t.Errorf("IsMappedMap(%q) = %v, want %v", tc.mapName, got, tc.want)
		}
	}
}

func BenchmarkMapDisplayName(b *testing.B) {
	inputs := []string{"c1m1_hotel", "c14m2_lighthouse", "uf1_rooftops"}
	b.ReportAllocs()
	for b.Loop() {
		for _, in := range inputs {
			_ = MapDisplayName(in)
		}
	}
}
