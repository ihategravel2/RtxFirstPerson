// Offline C++20 replay. No game, launcher or hook library required.
#include "../src/ReflectionCore.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace rtx;
using Scene = std::vector<std::uint8_t>;
constexpr std::size_t stride = 64;
std::string stage;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    stage + ", line " + std::to_string(__LINE__) + " failed " #expr); } while (false)

void readBytes(std::istream& input, void* ptr, std::size_t n) {
    CHECK(input.read(static_cast<char*>(ptr), static_cast<std::streamsize>(n)));
}
std::uint32_t readWord(std::istream& input) {
    std::uint32_t x{};
    readBytes(input, &x, sizeof x);
    return x;
}

void cameraTest(std::istream& input, Scene scene) {
    const auto factor = static_cast<float>(readWord(input)) * 0.5f;
    CHECK(factor == 4.f || factor == 5.5f);
    std::array<std::uint8_t, 48> expected{};
    readBytes(input, expected.data(), expected.size());
    std::size_t at = 0;
    while (at < scene.size() && scene[at + 51] != 1) at += stride;
    CHECK(at < scene.size());
    const auto original = scene;
    Matrix m{};
    m[15] = 1.f;
    for (std::size_t i = 0; i < 12; ++i)
        std::memcpy(&m[(i % 4) * 4 + i / 4], scene.data() + at + i * 4, 4);
    LightingHistory history{};
    CHECK(history.moveLighting(m, factor));
    CHECK(m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1);
    CHECK(!history.restoreDepth(scene, at));
    CHECK(scene == original);
    for (std::size_t i = 0; i < 12; ++i)
        std::memcpy(scene.data() + at + i * 4, &m[(i % 4) * 4 + i / 4], 4);
    CHECK(std::memcmp(scene.data() + at, expected.data(), 48) == 0);
    const auto scaled = scene;
    scene[at + 51] = 3;
    CHECK(!history.restoreDepth(scene, at));
    scene[at + 51] = 1;
    scene[at + 40] ^= 1;
    CHECK(!history.restoreDepth(scene, at));
    scene[at + 40] ^= 1;
    CHECK(scene == scaled);
    CHECK(history.restoreDepth(scene, at));
    CHECK(scene == original);
    history.reset();
    scene = scaled;
    CHECK(!history.restoreDepth(scene, at));
    CHECK(scene == scaled);
}

void capturedScenes(std::istream& input) {
    std::array<char, 4> magic{};
    readBytes(input, magic.data(), magic.size());
    CHECK(std::string(magic.data(), magic.size()) == "RTX1");
    for (int sample = 1; sample <= 81; ++sample) {
        stage = "scene " + std::to_string(sample);
        const auto n = readWord(input);
        const auto parts = readWord(input);
        const auto cameras = readWord(input);
        const auto count = readWord(input);
        CHECK(n > 0 && n <= 65536 && count <= 64);
        CHECK(sample <= 48 ? (count == 0 && parts == 0) :
              ((count == 4 || count == 5) && parts == 4 && cameras == 1));
        std::vector<std::size_t> offsets;
        for (std::uint32_t j = 0; j < count; ++j) offsets.push_back(readWord(input));
        Scene scene(n * stride);
        readBytes(input, scene.data(), scene.size());
        const auto original = scene;
        const auto pick = selectPlayer(scene);
        CHECK(scene == original);
        CHECK(pick.parts == parts && pick.view == cameras && pick.count == count);
        CHECK(std::equal(offsets.begin(), offsets.end(), pick.selected.begin()));
        for (const auto offset : offsets)
            CHECK(offset < scene.size() && offset % stride == 0 && scene[offset + 51] == 3);
        if (sample > 75) cameraTest(input, scene);
    }
    std::cout << "PASS  48 stock scenes, 27 reconstructed scenes, 6 live frames and camera round trips\n";
}

void poseReplay(std::istream& input) {
    stage = "pause";
    PoseGuard guard{};
    CHECK(!guard.begin(true)); // Cold pause with no preceding world pose
    for (int frame = 0; frame < 3; ++frame) {
        CHECK(guard.begin(frame != 0));
        for (int i = 0; i < 4; ++i) {
            const std::uint64_t actor = readWord(input);
            const auto mesh = readWord(input);
            const auto tag = static_cast<std::uint16_t>(readWord(input));
            const auto n = readWord(input);
            const auto slot = readWord(input);
            if (frame != 0) {
                CHECK(!guard.match(actor + (1ULL << 32), mesh, tag, n, slot, 0, -.206f, 0));
                CHECK(!guard.match(actor, mesh, tag, n, slot + 100, 0, -.206f, 0));
                CHECK(!guard.match(actor, mesh, 2, n, slot, 0, -.206f, 0));
            }
            CHECK(guard.match(actor, mesh, tag, n, slot, 0, frame ? -.1758f : -.206f, 0) == (frame != 0));
        }
        CHECK(guard.status().held == (frame ? 4u : 0u));
    }
    CHECK(guard.status().heldTotal == 8);
    CHECK(guard.begin(false));
    for (unsigned i = 0; i < 3; ++i)
        CHECK(!guard.match(1, i, 3, i ? 2 : 8, i, 0, -.206f, 0));
    CHECK(!guard.begin(true));
    guard.reset();
    CHECK(!guard.status().poseReady && !guard.status().held && !guard.status().paused);
    std::cout << "PASS  Pause, actor and slot isolation, resume, incomplete poses, reset\n";
}

Matrix add(Scene& scene, std::size_t i, std::uint8_t mask, std::uint64_t mesh,
           float scale, float x, float y, float z) {
    const std::array<float, 12> rows{scale,0,0,x, 0,scale,0,y, 0,0,scale,z};
    auto* bytes = scene.data() + i * stride;
    std::memcpy(bytes, rows.data(), 48);
    bytes[51] = mask;
    std::memcpy(bytes + 56, &mesh, sizeof mesh);
    Matrix result{};
    for (std::size_t j = 0; j < rows.size(); ++j)
        result[4 * (j % 4) + j / 4] = rows[j];
    result[15] = 1;
    return result;
}

void equipTest() {
    stage = "equip";
    Scene scene(7 * stride);
    EquipHint hint{};
    for (unsigned i = 0; i < 4; ++i)
        hint.root = add(scene, i, 3, i + 1, 15.f/256, 0, -.206f, 0);
    const auto item = [&](std::size_t i, std::uint8_t mask, std::uint64_t mesh) {
        return add(scene, i, mask, mesh, .08f, .31f, -.5f, .6f);
    };
    hint.item = item(4, 3, 101);
    const auto extra = [&] { return equipOffset(scene, selectPlayer(scene), hint); };
    CHECK(extra() == 256);
    add(scene, 5, 1, 200, .08f, .2f, -.7f, .4f);
    const auto before = scene;
    CHECK(extra() == 256);
    hint.first = 1;
    CHECK(extra() == -1);
    hint.first = std::numeric_limits<std::size_t>::max();
    CHECK(extra() == -1);
    hint.first = 0;
    CHECK(scene == before);
    add(scene, 5, 1, 101, .08f, .2f, -.7f, .4f);
    CHECK(extra() == -1);
    const auto normal = selectPlayer(scene);
    CHECK(normal.count == 5 && normal.parts == 4 && normal.selected[4] == 256);
    scene = before;
    item(4, 1, 101);
    CHECK(extra() == -1);
    item(4, 3, 0);
    CHECK(extra() == -1);
    scene = before;
    scene[stride + 7] ^= 0x80; // -0 instead of +0
    CHECK(extra() == -1);
    scene = before;
    scene[4 * stride + 28] ^= 1;
    CHECK(extra() == -1);
    scene = before;
    item(6, 3, 300);
    CHECK(extra() == -1);
    item(6, 3, 200);
    item(4, 3, 200);
    CHECK(selectPlayer(scene).count == 4); // Same camera mesh on two world items
    CHECK(selectPlayer(Bytes{}).count == 0);
    std::cout << "PASS  Equip transitions, camera isolation, missing and ambiguous items, exact matrix bits\n";
}

void boundsTest() {
    stage = "limits";
    Scene groups(10 * stride);
    for (unsigned i = 0; i < 10; ++i)
        add(groups, i, 3, i + 1, 15.f/256, i % 2 ? .06f : .11f, -.206f, 0);
    const auto nearest = selectPlayer(groups);
    CHECK(nearest.count == 5 && nearest.parts == 5);
    for (std::size_t i = 0; i < nearest.count; ++i)
        CHECK(nearest.selected[i] == stride * (2 * i + 1));
    groups.pop_back(); // Partial descriptor
    CHECK(selectPlayer(groups).count == 0);

    Scene many(65 * stride);
    for (unsigned i = 0; i < 65; ++i) add(many, i, 3, i + 1, 15.f/256, 0, -.206f, 0);
    CHECK(selectPlayer(many).count == 0);
    CHECK(selectPlayer(Bytes{many}.first(64 * stride)).count == 64);
    many.resize(65537 * stride);
    CHECK(selectPlayer(many).count == 0);

    Matrix matrix{};
    matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1;
    LightingHistory history{};
    CHECK(!history.moveLighting(matrix, -1));
    CHECK(!history.moveLighting(matrix, std::numeric_limits<float>::infinity()));
    matrix[14] = std::numeric_limits<float>::max();
    const auto initial = matrix;
    CHECK(!history.moveLighting(matrix, 4));
    CHECK(initial == matrix);
    matrix[14] = 0;
    Scene sample(stride);
    add(sample, 0, 1, 1, 4, 0, 0, 0);
    CHECK(!history.restoreDepth(sample, 0));
    for (unsigned i = 0; i < 17; ++i) {
        auto m = matrix;
        m[12] = static_cast<float>(i);
        CHECK(history.moveLighting(m, 4));
    }
    CHECK(!history.restoreDepth(sample, 0)); // Discarded oldest of 17 records
    add(sample, 0, 1, 1, 4, 64, 0, 0);
    CHECK(!history.restoreDepth(sample, 1));
    CHECK(!history.restoreDepth(sample, stride));
    CHECK(history.restoreDepth(sample, 0));
    Scene expected(stride);
    add(expected, 0, 1, 1, 1, 16, 0, 0);
    CHECK(sample == expected);
    std::cout << "PASS  Nearest root, malformed inputs, capacity limits and transform history\n";
}
} // namespace

int main(int argc, char** argv) try {
    stage = "open fixture";
    std::ifstream input(argc > 1 ? argv[1] : "tests/scenes.bin", std::ios::binary);
    CHECK(input.is_open());
    capturedScenes(input);
    poseReplay(input);
    CHECK(input.peek() == std::char_traits<char>::eof());
    equipTest();
    boundsTest();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL  " << error.what() << '\n';
    return 1;
}
