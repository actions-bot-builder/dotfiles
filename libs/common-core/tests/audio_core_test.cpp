#include <common-core/audio/peak_pyramid.h>
#include <common-core/audio/stereo_equalizer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

bool nearlyEqual(float first, float second, float tolerance = 1.0e-6f) {
  return std::abs(first - second) <= tolerance;
}

void compareWithBruteForce(const CommonCore::PeakPyramid &pyramid,
                           const std::vector<float> &samples,
                           std::int64_t startFrame, std::int64_t endFrame) {
  const std::int64_t totalFrames =
      static_cast<std::int64_t>(samples.size() / 2);
  const std::int64_t start = std::clamp(startFrame, std::int64_t{0}, totalFrames);
  const std::int64_t end = std::clamp(endFrame, start, totalFrames);
  CommonCore::PeakSample expected{};
  if (end > start) {
    expected = {1.0f, -1.0f, 1.0f, -1.0f};
    for (std::int64_t frame = start; frame < end; ++frame) {
      const float left = samples[static_cast<std::size_t>(frame * 2)];
      const float right = samples[static_cast<std::size_t>(frame * 2 + 1)];
      expected.minL = std::min(expected.minL, left);
      expected.maxL = std::max(expected.maxL, left);
      expected.minR = std::min(expected.minR, right);
      expected.maxR = std::max(expected.maxR, right);
    }
  }

  const CommonCore::PeakSample actual =
      pyramid.queryRange(samples.data(), totalFrames, startFrame, endFrame);
  require(nearlyEqual(actual.minL, expected.minL), "left minimum differs");
  require(nearlyEqual(actual.maxL, expected.maxL), "left maximum differs");
  require(nearlyEqual(actual.minR, expected.minR), "right minimum differs");
  require(nearlyEqual(actual.maxR, expected.maxR), "right maximum differs");
}

void peakPyramidMatchesDirectRanges() {
  constexpr std::int64_t frameCount = 12'345;
  std::vector<float> samples(static_cast<std::size_t>(frameCount * 2));
  float expectedAbsolutePeak = 0.0f;
  for (std::int64_t frame = 0; frame < frameCount; ++frame) {
    const float left = std::sin(static_cast<float>(frame) * 0.031f);
    const float right = std::cos(static_cast<float>(frame) * 0.017f) * 0.75f;
    samples[static_cast<std::size_t>(frame * 2)] = left;
    samples[static_cast<std::size_t>(frame * 2 + 1)] = right;
    expectedAbsolutePeak =
        std::max(expectedAbsolutePeak, std::max(std::abs(left), std::abs(right)));
  }
  samples[0] = 1.25f;
  samples[1] = -1.5f;
  expectedAbsolutePeak = 1.5f;

  CommonCore::PeakPyramid pyramid;
  float absolutePeak = -1.0f;
  pyramid.build(samples.data(), frameCount, &absolutePeak);
  require(!pyramid.isEmpty(), "a nonempty input should build peak levels");
  require(nearlyEqual(absolutePeak, expectedAbsolutePeak),
          "absolute peak differs from the input maximum");

  for (const auto &[start, end] :
       std::array<std::pair<std::int64_t, std::int64_t>, 9>{
           {{0, frameCount}, {10, 20}, {63, 130}, {511, 1'025},
            {4'094, 8'193}, {8'190, 12'340}, {-50, 80},
            {12'300, frameCount + 40}, {900, 899}}}) {
    compareWithBruteForce(pyramid, samples, start, end);
  }

  pyramid.build(nullptr, frameCount, &absolutePeak);
  require(pyramid.isEmpty(), "null samples should clear cached peak levels");
  require(absolutePeak == 0.0f, "empty input should reset the absolute peak");
}

void equalizerAppliesPreampAndBypassesFlatSettings() {
  CommonCore::StereoEqualizer equalizer;
  std::array<float, 4> samples{0.5f, -0.5f, 0.25f, -0.25f};
  equalizer.configure({}, 6.0, 48'000);
  require(!equalizer.isBypassed(), "nonzero preamp should enable processing");
  equalizer.processBlock(samples.data(), 2);
  const double linearGain = std::pow(10.0, 6.0 / 20.0);
  require(std::abs(samples[0] - 0.5 * linearGain) < 1.0e-6,
          "left channel preamp differs");
  require(std::abs(samples[1] + 0.5 * linearGain) < 1.0e-6,
          "right channel preamp differs");

  equalizer.configure({}, 0.0, 48'000);
  require(equalizer.isBypassed(), "flat settings should bypass processing");
  samples = {0.5f, -0.5f, 0.25f, -0.25f};
  equalizer.processBlock(samples.data(), 2);
  require(samples == std::array<float, 4>{0.5f, -0.5f, 0.25f, -0.25f},
          "bypassed processing must leave samples unchanged");
}

void equalizerKeepsFilterStateAcrossBlocks() {
  constexpr std::array<CommonCore::EqualizerBandSetting,
                       CommonCore::StereoEqualizer::kMaxBands>
      bands{{{31.0, 2.0},    {62.0, -1.5},   {125.0, 1.0},
             {250.0, -2.0},  {500.0, 1.5},   {1'000.0, -1.0},
             {2'000.0, 2.5}, {4'000.0, -2.5}, {8'000.0, 1.0},
             {16'000.0, -1.0}}};
  std::array<float, 1'024> whole{};
  for (std::size_t i = 0; i < whole.size(); ++i) {
    whole[i] = std::sin(static_cast<float>(i) * 0.013f) * 0.5f;
  }
  auto chunked = whole;

  CommonCore::StereoEqualizer wholeFilter;
  CommonCore::StereoEqualizer chunkedFilter;
  wholeFilter.configure(bands, -1.0, 48'000);
  chunkedFilter.configure(bands, -1.0, 48'000);
  wholeFilter.processBlock(whole.data(), 512);
  chunkedFilter.processBlock(chunked.data(), 137);
  chunkedFilter.processBlock(chunked.data() + 137 * 2, 512 - 137);

  for (std::size_t i = 0; i < whole.size(); ++i) {
    require(nearlyEqual(whole[i], chunked[i]),
            "equalizer filter state must continue across blocks");
    require(std::isfinite(whole[i]), "equalizer output must remain finite");
  }
}

} // namespace

int main() {
  peakPyramidMatchesDirectRanges();
  equalizerAppliesPreampAndBypassesFlatSettings();
  equalizerKeepsFilterStateAcrossBlocks();
}
