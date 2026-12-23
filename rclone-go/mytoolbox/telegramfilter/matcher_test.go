package telegramfilter

import "testing"

func TestMatchesRequiresEveryTerm(t *testing.T) {
	tests := []struct {
		name    string
		text    string
		queries [][]string
		want    bool
	}{
		{
			name:    "single term case insensitive",
			text:    "Sample Game available",
			queries: [][]string{{"sample game"}},
			want:    true,
		},
		{
			name:    "all terms required",
			text:    "Wireless Headphones available now",
			queries: [][]string{{"wireless", "headphones"}},
			want:    true,
		},
		{
			name:    "one missing term rejects query",
			text:    "Wireless Headphones available now",
			queries: [][]string{{"headphones", "max"}},
			want:    false,
		},
		{
			name:    "second query can match",
			text:    "Sample Game available",
			queries: [][]string{{"headphones"}, {"sample game", "available"}},
			want:    true,
		},
		{
			name:    "empty query never matches",
			text:    "anything",
			queries: [][]string{{}},
			want:    false,
		},
		{
			name:    "blank term never matches",
			text:    "anything",
			queries: [][]string{{"anything", "  "}},
			want:    false,
		},
		{
			name:    "unicode case folding",
			text:    "Oferta de PELÍCULA española",
			queries: [][]string{{"película", "ESPAÑOLA"}},
			want:    true,
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			if got := Matches(tc.text, tc.queries); got != tc.want {
				t.Fatalf("Matches() = %v, want %v", got, tc.want)
			}
		})
	}
}
