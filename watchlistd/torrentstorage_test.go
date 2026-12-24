package watchlist

import (
	"bytes"
	"context"
	"testing"

	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"
	"github.com/anacrolix/torrent/metainfo"
	"github.com/anacrolix/torrent/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

const testPieceLength = 16 << 10

func testTorrentInfo(pieceCount int) *metainfo.Info {
	return &metainfo.Info{
		Name:        "test.bin",
		PieceLength: testPieceLength,
		Pieces:      make([]byte, 20*pieceCount),
		Files:       []metainfo.FileInfo{{Length: int64(pieceCount) * testPieceLength}},
	}
}

func openTestTorrent(t *testing.T, memory *streaming.MemoryPieceStorage, info *metainfo.Info) *storage.Torrent {
	t.Helper()
	client := storage.NewClient(memory)
	torrent, err := client.OpenTorrent(context.Background(), info, metainfo.Hash{})
	require.NoError(t, err)
	t.Cleanup(func() { _ = torrent.Close() })
	return torrent
}

func writePiece(t *testing.T, piece storage.Piece, data []byte) {
	t.Helper()
	n, err := piece.WriteAt(data, 0)
	require.NoError(t, err)
	require.Equal(t, len(data), n)
	require.NoError(t, piece.MarkComplete())
}

func readPiece(t *testing.T, piece storage.Piece, length int) ([]byte, error) {
	t.Helper()
	buffer := make([]byte, length)
	n, err := piece.ReadAt(buffer, 0)
	return buffer[:n], err
}

func TestMemoryPieceStorageRoundTrip(t *testing.T) {
	memory := streaming.NewMemoryPieceStorage(testPieceLength)
	info := testTorrentInfo(2)
	torrent := openTestTorrent(t, memory, info)

	data := bytes.Repeat([]byte("a"), testPieceLength)
	writePiece(t, torrent.Piece(info.Piece(0)), data)

	assert.Equal(t, storage.Completion{Ok: true, Complete: true},
		torrent.Piece(info.Piece(0)).Completion())
	assert.Equal(t, storage.Completion{Ok: true, Complete: false},
		torrent.Piece(info.Piece(1)).Completion())

	got, err := readPiece(t, torrent.Piece(info.Piece(0)), testPieceLength)
	require.NoError(t, err)
	assert.Equal(t, data, got)
	assert.Equal(t, int64(testPieceLength), memory.UsedBytes())
}

func TestMemoryPieceStoragePartialWriteIsZeroFilled(t *testing.T) {
	memory := streaming.NewMemoryPieceStorage(testPieceLength)
	info := testTorrentInfo(1)
	torrent := openTestTorrent(t, memory, info)
	piece := torrent.Piece(info.Piece(0))

	writePiece(t, piece, []byte("hello"))
	got, err := readPiece(t, piece, testPieceLength)
	require.NoError(t, err)
	assert.Equal(t, []byte("hello"), got[:5])
	assert.Equal(t, make([]byte, testPieceLength-5), got[5:])
}

func TestMemoryPieceStorageReadsMissingDataAsIncomplete(t *testing.T) {
	memory := streaming.NewMemoryPieceStorage(testPieceLength)
	info := testTorrentInfo(1)
	torrent := openTestTorrent(t, memory, info)

	_, err := readPiece(t, torrent.Piece(info.Piece(0)), testPieceLength)
	assert.Error(t, err, "an untouched piece must fail a read so the reader resyncs")
}

func TestMemoryPieceStorageEvictsLeastRecentlyUsedPieces(t *testing.T) {
	memory := streaming.NewMemoryPieceStorage(2 * testPieceLength)
	memory.ProtectWindow = 0
	memory.SweepInterval = 0
	info := testTorrentInfo(4)
	torrent := openTestTorrent(t, memory, info)

	for index := 0; index < 4; index++ {
		writePiece(t, torrent.Piece(info.Piece(index)),
			bytes.Repeat([]byte{byte('a' + index)}, testPieceLength))
	}

	assert.LessOrEqual(t, memory.UsedBytes(), int64(2*testPieceLength))
	assert.Equal(t, storage.Completion{Ok: true, Complete: false},
		torrent.Piece(info.Piece(0)).Completion(), "the oldest piece is evicted first")
	assert.Equal(t, storage.Completion{Ok: true, Complete: true},
		torrent.Piece(info.Piece(3)).Completion(), "the newest piece is kept")

	// A re-download of the evicted piece fits back in (the sweep runs again).
	writePiece(t, torrent.Piece(info.Piece(0)),
		bytes.Repeat([]byte{'z'}, testPieceLength))
	assert.Equal(t, storage.Completion{Ok: true, Complete: true},
		torrent.Piece(info.Piece(0)).Completion())
	assert.LessOrEqual(t, memory.UsedBytes(), int64(2*testPieceLength))
}

func TestMemoryPieceStorageMarkNotCompleteFreesData(t *testing.T) {
	memory := streaming.NewMemoryPieceStorage(testPieceLength)
	info := testTorrentInfo(1)
	torrent := openTestTorrent(t, memory, info)
	piece := torrent.Piece(info.Piece(0))

	writePiece(t, piece, bytes.Repeat([]byte("a"), testPieceLength))
	require.Equal(t, int64(testPieceLength), memory.UsedBytes())

	require.NoError(t, piece.MarkNotComplete())
	assert.Zero(t, memory.UsedBytes())
	assert.Equal(t, storage.Completion{Ok: true, Complete: false}, piece.Completion())
}

func TestMemoryPieceStoragePurgeReleasesPieces(t *testing.T) {
	memory := streaming.NewMemoryPieceStorage(2 * testPieceLength)
	info := testTorrentInfo(2)
	torrent := openTestTorrent(t, memory, info)

	writePiece(t, torrent.Piece(info.Piece(0)), bytes.Repeat([]byte("a"), testPieceLength))
	writePiece(t, torrent.Piece(info.Piece(1)), bytes.Repeat([]byte("b"), testPieceLength))
	require.Equal(t, int64(2*testPieceLength), memory.UsedBytes())

	assert.Equal(t, int64(2*testPieceLength), memory.Purge(metainfo.Hash{}))
	assert.Zero(t, memory.UsedBytes())
	assert.Equal(t, storage.Completion{Ok: true, Complete: false},
		torrent.Piece(info.Piece(0)).Completion(), "a purged piece has to be fetched again")
}

func TestMemoryPieceStorageCloseReleasesEverything(t *testing.T) {
	memory := streaming.NewMemoryPieceStorage(2 * testPieceLength)
	info := testTorrentInfo(2)
	torrent := openTestTorrent(t, memory, info)

	writePiece(t, torrent.Piece(info.Piece(0)), bytes.Repeat([]byte("a"), testPieceLength))
	writePiece(t, torrent.Piece(info.Piece(1)), bytes.Repeat([]byte("b"), testPieceLength))
	require.Equal(t, int64(2*testPieceLength), memory.UsedBytes())

	require.NoError(t, torrent.Close())
	assert.Zero(t, memory.UsedBytes())
}
