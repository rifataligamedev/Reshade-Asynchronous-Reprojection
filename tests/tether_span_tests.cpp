// CPU equivalence tests for the continuous-warp span search and its sparse-max replacement.
// The production HLSL is additionally compiled and image-compared by pipeline_tests on a D3D12 GPU.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <random>
#include <utility>
#include <vector>

struct Grid {
    std::uint32_t width = 0, height = 0;
    std::vector<float> values;

    float at(std::uint32_t x, std::uint32_t y) const {
        return values[std::size_t(y) * width + x];
    }
};

struct MaxLevel {
    std::uint32_t width = 0, height = 0;
    std::vector<float> values;

    float at(int x, int y) const {
        return values[std::size_t(y) * width + std::uint32_t(x)];
    }
};

// The shader enables the sparse path only when both active map dimensions are >= 16.
// Mirrors cs_tether_max: each level combines four already-quantized reaches separated by
// the previous level's side. check_grid builds the reach map with the original log2/floor/exp2 rule.
static std::vector<MaxLevel> build_sparse_max(const Grid& input) {
    const std::uint32_t extent = std::min({input.width, input.height, 35u});
    std::uint32_t level_count = 0;
    for (std::uint32_t n = extent; n > 1; n >>= 1) ++level_count;

    std::vector<MaxLevel> levels;
    levels.reserve(level_count);
    std::vector<float> source = input.values;
    std::uint32_t source_width = input.width, source_height = input.height;
    std::uint32_t previous_side = 1;

    for (std::uint32_t level = 0; level < level_count; ++level) {
        const std::uint32_t destination_width = source_width - previous_side;
        const std::uint32_t destination_height = source_height - previous_side;
        MaxLevel destination;
        destination.width = destination_width;
        destination.height = destination_height;
        destination.values.resize(std::size_t(destination_width) * destination_height);

        for (std::uint32_t y = 0; y < destination_height; ++y) {
            for (std::uint32_t x = 0; x < destination_width; ++x) {
                const float a = source[std::size_t(y) * source_width + x];
                const float b = source[std::size_t(y) * source_width + x + previous_side];
                const float c = source[std::size_t(y + previous_side) * source_width + x];
                const float d = source[std::size_t(y + previous_side) * source_width + x + previous_side];
                destination.values[std::size_t(y) * destination_width + x] = std::max(std::max(a, b), std::max(c, d));
            }
        }

        source = std::move(destination.values);
        source_width = destination_width;
        source_height = destination_height;
        levels.push_back({destination_width, destination_height, std::move(source)});
        source = levels.back().values;
        previous_side <<= 1;
    }
    return levels;
}

// Mirrors tether_sparse_rect: up to nine square-table reads cover the requested rectangle exactly.
static float sparse_rect_max(const std::vector<MaxLevel>& levels, int lo_x, int lo_y, int hi_x, int hi_y) {
    const std::uint32_t extent_x = std::uint32_t(hi_x - lo_x + 1);
    const std::uint32_t extent_y = std::uint32_t(hi_y - lo_y + 1);
    const std::uint32_t min_extent = std::min(extent_x, extent_y);
    std::uint32_t level = 0;
    for (std::uint32_t n = min_extent; n > 1; n >>= 1) ++level;
    if (level == 0 || level > levels.size()) return std::numeric_limits<float>::quiet_NaN();

    const int side = 1 << level;
    const int last_x = hi_x - (side - 1);
    const int last_y = hi_y - (side - 1);
    std::array<int, 3> xs{}, ys{};
    int nx = 1, ny = 1;
    xs[0] = lo_x;
    ys[0] = lo_y;
    const int mid_x = lo_x + side, mid_y = lo_y + side;
    if (mid_x < last_x) xs[nx++] = mid_x;
    if (last_x != lo_x) xs[nx++] = last_x;
    if (mid_y < last_y) ys[ny++] = mid_y;
    if (last_y != lo_y) ys[ny++] = last_y;

    const MaxLevel& table = levels[level - 1];
    float result = 0.0f;
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x)
            result = std::max(result, table.at(xs[x], ys[y]));
    return result;
}

// Mirrors the six-tier HLSL replacement. The radii are derived from the old reach test:
// 8 * max(max(abs(delta) - 1, 0)) <= 2 * floor_power_of_two(need).
static float span_sparse_at(const Grid& input, const std::vector<MaxLevel>& levels, std::uint32_t x, std::uint32_t y) {
    struct Tier { float threshold; int radius; };
    static constexpr Tier tiers[] = {{64.0f, 17}, {32.0f, 9}, {16.0f, 5}, {8.0f, 3}, {4.0f, 2}, {2.0f, 1}};
    const int max_x = int(input.width) - 1, max_y = int(input.height) - 1;
    for (const Tier tier : tiers) {
        const int radius = tier.radius;
        const float maximum = sparse_rect_max(levels, std::max(int(x) - radius, 0), std::max(int(y) - radius, 0),
                                              std::min(int(x) + radius, max_x), std::min(int(y) + radius, max_y));
        if (maximum >= tier.threshold) return tier.threshold;
    }
    const float maximum = sparse_rect_max(levels, std::max(int(x) - 1, 0), std::max(int(y) - 1, 0),
                                          std::min(int(x) + 1, max_x), std::min(int(y) + 1, max_y));
    return maximum >= 2.0f ? 2.0f : maximum > 0.0f ? 1.0f : 0.0f;
}

// The original cs_tether_span, retained here as the brute-force reference oracle.
static std::vector<float> build_reaches(const Grid& input) {
    std::vector<float> reaches(input.values.size(), 0.0f);
    for (std::size_t i = 0; i < input.values.size(); ++i) {
        const float need = std::min(input.values[i], 64.0f);
        if (need > 0.0f)
            reaches[i] = need < 1.0f ? 1.0f : std::exp2(std::floor(std::log2(need)));
    }
    return reaches;
}

static float span_brute_at(const Grid& input, const std::vector<float>& reaches, std::uint32_t x, std::uint32_t y) {
    float result = 0.0f;
    for (int dy = -17; dy <= 17; ++dy) {
        for (int dx = -17; dx <= 17; ++dx) {
            const int qx = int(x) + dx, qy = int(y) + dy;
            if (qx < 0 || qy < 0 || qx >= int(input.width) || qy >= int(input.height)) continue;
            const float reach = reaches[std::size_t(qy) * input.width + std::uint32_t(qx)];
            const float distance = float(std::max(std::max(std::abs(dx) - 1, std::abs(dy) - 1), 0));
            if (reach > 0.0f && distance * 8.0f <= 2.0f * reach) result = std::max(result, reach);
        }
    }
    return result;
}

static bool check_grid(const Grid& grid, const char* label) {
    const auto reaches = build_reaches(grid);
    const Grid reach_grid{grid.width, grid.height, reaches};
    // The pyramid stores the original solver's per-tile power-of-two reach, not raw need values.
    const auto levels = build_sparse_max(reach_grid);
    for (std::uint32_t y = 0; y < grid.height; ++y) {
        for (std::uint32_t x = 0; x < grid.width; ++x) {
            const float expected = span_brute_at(grid, reaches, x, y);
            const float actual = span_sparse_at(grid, levels, x, y);
            if (expected != actual) {
                std::printf("FAIL %s %ux%u at (%u,%u): reference %.9g, pyramid %.9g\n",
                            label, grid.width, grid.height, x, y, expected, actual);
                return false;
            }
        }
    }
    return true;
}

int main() {
    std::mt19937 rng(0x5A17C0DEu);
    std::uniform_real_distribution<float> random_need(0.0f, 80.0f);
    const std::array<std::uint32_t, 5> dimensions = {{16, 17, 31, 35, 64}};
    const std::array<float, 16> boundary_values = {{
        0.0f,
        std::numeric_limits<float>::denorm_min(),
        std::nextafter(1.0f, 0.0f), 1.0f,
        std::nextafter(2.0f, 0.0f), 2.0f,
        std::nextafter(4.0f, 0.0f), 4.0f,
        std::nextafter(8.0f, 0.0f), 8.0f,
        std::nextafter(16.0f, 0.0f), 16.0f,
        std::nextafter(32.0f, 0.0f), 32.0f,
        std::nextafter(64.0f, 0.0f), 64.0f
    }};

    std::uint32_t grids_checked = 0;
    for (const std::uint32_t height : dimensions) {
        for (const std::uint32_t width : dimensions) {
            Grid grid{width, height, std::vector<float>(std::size_t(width) * height)};
            for (int pattern = 0; pattern < 3; ++pattern) {
                for (std::size_t i = 0; i < grid.values.size(); ++i) {
                    if (pattern == 0) {
                        grid.values[i] = random_need(rng);
                    } else if (pattern == 1) {
                        grid.values[i] = boundary_values[(i * 7 + width * 3 + height) % boundary_values.size()];
                    } else {
                        grid.values[i] = (rng() % 13u == 0u) ? boundary_values[rng() % boundary_values.size()] : 0.0f;
                    }
                }
                if (!check_grid(grid, pattern == 0 ? "random" : pattern == 1 ? "threshold-boundary" : "sparse")) return 1;
                ++grids_checked;
            }
        }
    }

    std::printf("PASS: sparse span pyramid matches the original neighborhood scan on %u grids (all output tiles)\n",
                grids_checked);
    return 0;
}
