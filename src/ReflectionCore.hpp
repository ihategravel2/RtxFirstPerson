#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

// CPU-only selection and transform logic for the 1.26.60.05 DXR scene.
// No renderer pointers survive a call. All per-frame storage is bounded.
namespace rtx {

using Bytes = std::span<const std::uint8_t>;
using Matrix = std::array<float, 16>; // Gather format, column-major.

struct Pick {
    std::array<std::size_t, 64> selected{}; // Byte offsets, body before items.
    std::size_t count{};
    std::size_t parts{};
    std::size_t view{};
};

struct EquipHint {
    std::size_t first{}; // Descriptor index of the first body part.
    Matrix root{};
    Matrix item{};
};

namespace detail {
static_assert(sizeof(float) == 4 && std::endian::native == std::endian::little);
inline constexpr std::size_t stride = 64, mask = 51, accelerationStructure = 56;

inline bool validScene(Bytes data) noexcept {
    return data.size() <= 65536 * stride && data.size() % stride == 0;
}

template <class T>
inline T read(Bytes data, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, data.data() + offset, sizeof(T));
    return value;
}

struct Root {
    float x, y, z;
    bool operator==(const Root&) const noexcept = default;

    double horizontal2() const noexcept { return double(x) * x + double(z) * z; }
    double distance2() const noexcept {
        const double dy = y + 0.206;
        return horizontal2() + dy * dy;
    }
};

inline Root position(Bytes data, std::size_t j) noexcept {
    return {read<float>(data, j + 12), read<float>(data, j + 28), read<float>(data, j + 44)};
}

inline bool bodyPart(Bytes data, std::size_t j, Root p) noexcept {
    if (!(p.horizontal2() < 0.16 && p.y > -1.1 && p.y < 0.5)) return false;
    const double a = read<float>(data, j), b = read<float>(data, j + 16), c = read<float>(data, j + 32);
    return std::abs(std::sqrt(a*a + b*b + c*c) - 15.0 / 256.0) < 0.002;
}

// The scene stores 3 rows of 4 floats. Preserve all bits, including signed zero.
using Transform = std::array<float, 12>;
inline Transform rows(const Matrix& input) noexcept {
    Transform out;
    for (std::size_t r = 0; r < 3; ++r)
        for (std::size_t c = 0; c < 4; ++c)
            out[r * 4 + c] = input[c * 4 + r];
    return out;
}
inline bool same(Bytes data, std::size_t j, const Transform& rows) noexcept {
    return std::memcmp(data.data() + j, rows.data(), 48) == 0;
}
} // namespace detail

// Find an eye-relative group with at least four co-located player meshes.
// On an unexpected number of candidates, leave all descriptors unchanged.
inline Pick selectPlayer(Bytes data) noexcept {
    using namespace detail;
    if (!validScene(data)) return {};
    struct Group { Root root; std::size_t size; };
    struct Hand { std::uint64_t address; std::size_t offset, matches; };
    std::array<Group, 64> groups;
    std::array<Hand, 64> hands;
    std::size_t groupCount = 0, handCount = 0;
    Pick result;
    for (std::size_t j = 0; j < data.size(); j += stride) {
        if (data[j + mask] == 1) {
            ++result.view;
            const auto address = read<std::uint64_t>(data, j + accelerationStructure);
            if (!address) continue;
            std::size_t i = 0;
            while (i < handCount && hands[i].address != address) ++i;
            if (i == handCount) {
                if (handCount == hands.size()) return {};
                hands[handCount++] = {address, 0, 0};
            }
        } else if (data[j + mask] == 3) {
            const auto pos = position(data, j);
            if (!bodyPart(data, j, pos)) continue;
            std::size_t i = 0;
            while (i < groupCount && groups[i].root != pos) ++i;
            if (i == groupCount) {
                if (groupCount == groups.size()) return {};
                groups[groupCount++] = {pos, 0};
            }
            ++groups[i].size;
        }
    }

    const Group* best = nullptr;
    for (std::size_t i = 0; i < groupCount; ++i) {
        const auto& group = groups[i];
        if (group.size >= 4 && (!best || group.root.distance2() < best->root.distance2()))
            best = &group;
    }
    if (!best) return result;
    if (best->size > result.selected.size()) return {};

    for (std::size_t j = 0; j < data.size(); j += stride) {
        if (data[j + mask] != 3) continue;
        const auto pos = position(data, j);
        if (!(pos.horizontal2() + double(pos.y) * pos.y < 4)) continue;
        if (bodyPart(data, j, pos)) {
            if (pos == best->root) {
                if (result.count >= result.selected.size()) return {};
                result.selected[result.count++] = j;
            }
        } else if (handCount) {
            const auto address = read<std::uint64_t>(data, j + accelerationStructure);
            for (std::size_t i = 0; i < handCount; ++i) {
                if (hands[i].address != address) continue;
                ++hands[i].matches;
                hands[i].offset = j;
                break;
            }
        }
    }
    if (result.count != best->size) return {};
    result.parts = result.count;
    // Only associate a world item if exactly one nearby object shares the
    // camera mesh's bottom-level acceleration structure.
    for (std::size_t i = 0; i < handCount; ++i) {
        if (hands[i].matches != 1) continue;
        if (result.count == result.selected.size()) return {};
        result.selected[result.count++] = hands[i].offset;
    }
    return result;
}

// A new world item can appear while the camera still shows the previous item.
// Require an exact, unique transform match within the current player's batch.
inline std::ptrdiff_t equipOffset(Bytes data, const Pick& pick, const EquipHint& hint) noexcept {
    using namespace detail;
    if (!validScene(data) || pick.parts != 4 || pick.count != 4 ||
        data.size() < 5 * stride || hint.first > data.size() / stride - 5) return -1;
    const auto first = hint.first * stride;
    const auto root = rows(hint.root);
    for (std::size_t n = 0; n < 4; ++n) {
        const auto j = first + n * stride;
        if (pick.selected[n] != j || data[j + mask] != 3 || !same(data, j, root)) return -1;
    }
    const auto item = first + 4 * stride;
    const auto expected = rows(hint.item);
    if (data[item + mask] != 3 || !same(data, item, expected) ||
        !read<std::uint64_t>(data, item + accelerationStructure)) return -1;
    for (std::size_t j = 0; j < data.size(); j += stride)
        if (j != item && data[j + mask] == 3 && same(data, j, expected)) return -1;
    return static_cast<std::ptrdiff_t>(item);
}

class LightingHistory {
    struct Pair { detail::Transform original, lit; };
    std::array<Pair, 16> pairs_{};
    std::size_t next_ = 0, used_ = 0;

public:
    void reset() noexcept { next_ = used_ = 0; }

    // Move only the first three spatial rows along the same camera rays.
    // Commit the transform and its restore key together after validation.
    bool moveLighting(Matrix& matrix, float factor) noexcept {
        if (!(factor > 0) || !std::isfinite(factor)) return false;
        Matrix scaled = matrix;
        for (std::size_t i = 0; i < scaled.size(); ++i) {
            if (i % 4 == 3) continue;
            if (!std::isfinite(scaled[i])) return false;
            scaled[i] *= factor;
            if (!std::isfinite(scaled[i])) return false;
        }
        pairs_[next_] = {detail::rows(matrix), detail::rows(scaled)};
        next_ = (next_ + 1) % pairs_.size();
        if (used_ < pairs_.size()) ++used_;
        matrix = scaled;
        return true;
    }

    bool restoreDepth(std::span<std::uint8_t> data, std::size_t offset) const noexcept {
        using namespace detail;
        if (!validScene(data) || offset % stride || offset >= data.size() || data[offset + mask] != 1)
            return false;
        for (std::size_t i = 0; i < used_; ++i) {
            const auto& pair = pairs_[(next_ + pairs_.size() - 1 - i) % pairs_.size()];
            if (!same(data, offset, pair.lit)) continue;
            std::memcpy(data.data() + offset, pair.original.data(), 48);
            return true;
        }
        return false;
    }
};

// Track identities, never copied game-owned bone data. A paused pose is
// reusable only for the same actor, mesh, batch, size and live cache slot.
class PoseGuard {
    struct Key {
        std::uintptr_t mesh, slot;
        std::uint16_t tag;
        std::uint32_t count;
        bool operator==(const Key&) const noexcept = default;
    };
    struct Group {
        std::uint64_t actor;
        detail::Root root;
        std::array<Key, 4> keys;
        std::size_t size, mainCount, headCount;
        bool overflow;

        bool contains(Key key) const noexcept {
            for (std::size_t i = 0; i < size; ++i)
                if (keys[i] == key) return true;
            return false;
        }
        bool complete() const noexcept {
            return !overflow && size == 4 && mainCount == 1 && headCount == 1;
        }
        void add(Key key) noexcept {
            if (overflow || contains(key)) return;
            if (size == keys.size()) { overflow = true; return; }
            keys[size++] = key;
            if (key.tag == 3 && key.count == 8) ++mainCount;
            if (key.tag == 6 && key.count == 2) ++headCount;
        }
    };
    std::array<Group, 12> pending_{};
    std::size_t used_ = 0;
    Group accepted_{};
    bool paused_ = false;
    std::uint32_t held_ = 0;
    std::uint64_t heldTotal_ = 0;

public:
    struct Status {
        bool paused, poseReady;
        std::uint32_t held;
        std::uint64_t heldTotal;
    };
    Status status() const noexcept { return {paused_, accepted_.complete(), held_, heldTotal_}; }
    void reset() noexcept {
        used_ = held_ = 0;
        accepted_ = {};
        paused_ = false;
    }
    bool begin(bool paused) noexcept {
        if (!paused_) {
            const Group* best = nullptr;
            for (std::size_t i = 0; i < used_; ++i) {
                const auto& g = pending_[i];
                if (g.complete() && (!best || g.root.distance2() < best->root.distance2())) best = &g;
            }
            accepted_ = best ? *best : Group{};
        }
        used_ = held_ = 0;
        paused_ = paused;
        return !paused_ || accepted_.complete();
    }
    bool match(std::uint64_t actor, std::uintptr_t mesh, std::uint16_t tag, std::uint32_t count,
               std::uintptr_t slot, float x, float y, float z) noexcept {
        const Key key{mesh, slot, tag, count};
        if (paused_) {
            if (!accepted_.complete() || accepted_.actor != actor || !accepted_.contains(key)) return false;
            ++held_;
            ++heldTotal_;
            return true;
        }
        const detail::Root root{x, y, z};
        if (!std::isfinite(root.distance2())) return false;
        for (std::size_t i = 0; i < used_; ++i) {
            if (pending_[i].actor == actor && pending_[i].root == root) {
                pending_[i].add(key);
                return false;
            }
        }
        if (used_ == pending_.size()) return false;
        auto& g = pending_[used_++];
        g = {};
        g.actor = actor;
        g.root = root;
        g.add(key);
        return false;
    }
};

} // namespace rtx
