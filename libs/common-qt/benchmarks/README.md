# LruCache hit benchmark

From the package root, build and run with:

```sh
c++ -std=c++23 -O3 -DNDEBUG $(pkg-config --cflags Qt6Core) \
  -I include \
  benchmarks/lru_cache_bench.cpp \
  $(pkg-config --libs Qt6Core) -o /tmp/lru-cache-bench
/tmp/lru-cache-bench
```

The benchmark compares the pre-refactor `QHash + QList::removeAll()` baseline,
a `std::list` plus key-to-iterator candidate, and the current `LruCache`. Each
cache is preloaded to capacity. The trace runs 1,000,000 all-hit accesses: 80%
come from a hot set containing one eighth of the keys and 20% are uniform across
the entire capacity. A fixed seed makes each trace repeatable. Five timed runs
are sorted and the median is reported; trace creation and cache setup happen
outside the timed section. Values are `int` and keys are `QString`.

This synthetic trace models repeated access to a hot visible subset. It is not
a production access trace or a substitute for application profiling.

One run on x86_64 with GCC 16.2.1 and Qt Core 6.12.0 reported these median
times (ms per 1,000,000 hits):

| Capacity | Prior QList scan | List + iterator candidate | `LruCache` | Prior/current speedup |
|---:|---:|---:|---:|---:|
| 200 | 1255.47 | 32.09 | 32.58 | 38.5x |
| 400 | 2299.96 | 30.30 | 30.51 | 75.4x |
| 500 | 2767.04 | 30.97 | 31.29 | 88.4x |

# Waveform peak cost for long audio

`waveform_peaks_bench.cpp` times one `AudioPeaks::compute()` — the ffmpeg decode
behind a `WaveformBar` — cold and again from the peak cache, and reports the
process's peak resident set. From the package root:

```sh
c++ -std=c++23 -O2 -DNDEBUG $(pkg-config --cflags Qt6Core) -I include \
  benchmarks/waveform_peaks_bench.cpp src/media/audio_peaks.cpp \
  $(pkg-config --libs Qt6Core) -fPIC -o /tmp/waveform-peaks-bench
/tmp/waveform-peaks-bench /tmp/audiobook.mp3 1200
```

Fixtures were generated with ffmpeg (`sine=frequency=220`, mono, 32 kbit/s mp3).
One run on this machine (i7-13850HX, GCC 16.2.1, Qt Core 6.12.1, ffmpeg 9.1),
1200 columns:

| Recording | File size | Cold decode | Cached | Peak RSS |
|---|---:|---:|---:|---:|
| 5 minutes | 1.1 MiB | 146 ms | 0 ms | 16 MiB |
| 2 hours | 27.5 MiB | 2.20 s | 0 ms | 81 MiB |

The decode cost grows with duration because ffmpeg must stream the whole file
(the peaks themselves stay at 1200 columns); the peak data cached on disk is a
few kilobytes either way. That is why the file preview pane draws a waveform up
to 20 minutes (about 0.4 s and ~20 MiB) and a plain seek slider past it
(`FilePreviewAudioPanel::kWaveformLimitMs`). The decode runs on a worker, so the
trade is one core for a couple of seconds, not a frozen preview.
