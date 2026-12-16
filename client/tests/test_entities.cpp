#include "avatar/AvatarCatalog.h"
#include "chat/ChatModel.h"
#include "formats/Pif.h"
#include "network/NpcReplayDriver.h"
#include "render/Image.h"
#include "render/SoftwareRenderer.h"
#include "resource/CachedImageProvider.h"
#include "resource/NzDecoder.h"
#include "resource/PakResourceProvider.h"
#include "resource/ResourceProvider.h"
#include "scene/Character.h"
#include "scene/Entity.h"
#include "scene/LocalEntityFactory.h"
#include "scene/MapScene.h"
#include "scene/WorldObjectStore.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;

void check(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

dhsh::Image pixel(unsigned red, unsigned green, unsigned blue) {
    dhsh::Image result;
    result.width = 1;
    result.height = 1;
    result.rgba = {
        static_cast<std::byte>(red),
        static_cast<std::byte>(green),
        static_cast<std::byte>(blue),
        std::byte{0xff},
    };
    return result;
}

dhsh::AnimationClip clip(
    std::int32_t anchor_x,
    std::int32_t anchor_y,
    const std::vector<dhsh::Image>& images) {
    std::vector<dhsh::AnimationFrame> frames;
    for (const dhsh::Image& image : images) {
        frames.push_back(dhsh::AnimationFrame{image, anchor_x, anchor_y, 80});
    }
    return dhsh::AnimationClip(std::move(frames));
}

void append_u32(Bytes& output, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        output.push_back(static_cast<std::byte>((value >> shift) & 0xffU));
    }
}

void set_u32(Bytes& output, std::size_t offset, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        output[offset + shift / 8] = static_cast<std::byte>((value >> shift) & 0xffU);
    }
}

void append_text(Bytes& output, std::string_view text) {
    for (const char value : text) {
        output.push_back(static_cast<std::byte>(value));
    }
}

void append_fixed(Bytes& output, std::string_view text, std::size_t size) {
    append_text(output, text);
    output.resize(output.size() + size - text.size(), std::byte{0});
}

Bytes nz(const Bytes& payload) {
    Bytes result;
    append_text(result, "NZ");
    result.push_back(std::byte{0});
    result.push_back(std::byte{0});
    append_u32(result, static_cast<std::uint32_t>(payload.size()));
    append_u32(result, static_cast<std::uint32_t>(payload.size()));
    result.insert(result.end(), payload.begin(), payload.end());
    return result;
}

class MemoryResources final : public dhsh::ResourceProvider {
public:
    void add(std::string path, Bytes data) {
        files.insert_or_assign(std::move(path), std::move(data));
    }

    Bytes bytes(std::string_view path) override {
        requests.emplace_back(path);
        return files.at(std::string(path));
    }

    bool exists(std::string_view path) const override {
        requests.emplace_back(path);
        return files.find(std::string(path)) != files.end();
    }

    mutable std::vector<std::string> requests;

private:
    std::unordered_map<std::string, Bytes> files;
};

class GreenManProvider final : public dhsh::ManObjectProvider {
public:
    std::optional<dhsh::MapObjectFrame> load_first_frame(
        const dhsh::ManEntry&) override {
        return dhsh::MapObjectFrame{pixel(0, 200, 0), 0, 0, 80};
    }
};

Bytes make_cel() {
    Bytes result;
    append_text(result, "CEL");
    result.push_back(std::byte{0});
    append_u32(result, 2);
    append_u32(result, 27);
    append_u32(result, 0);
    append_u32(result, 4);
    append_u32(result, 3);
    result.resize(27, std::byte{0});
    return result;
}

Bytes make_man() {
    Bytes result;
    append_text(result, "MAN");
    result.push_back(std::byte{0});
    append_u32(result, 4);
    append_u32(result, 0);
    append_u32(result, 0);
    append_u32(result, 28);
    append_u32(result, 100);
    append_u32(result, 2);
    for (const std::int32_t x : {1, 2}) {
        append_fixed(result, "green", 64);
        for (const std::int32_t value : {x, 20, 0, 0, 0, 0, 0, 0, 0}) {
            append_u32(result, static_cast<std::uint32_t>(value));
        }
    }
    set_u32(result, 8, static_cast<std::uint32_t>(result.size()));
    return result;
}

struct MlkFixture {
    std::string target = "YTF_YaMen.map";
    std::int32_t dest_x = 0;
    std::int32_t dest_y = 0;
    std::int32_t extra0 = 1;
};

Bytes make_mlk(const std::vector<MlkFixture>& links = {
        MlkFixture{"YTF_YaMen.map", 6960, 2128, 1}}) {
    Bytes result;
    append_text(result, "lnk");
    result.push_back(std::byte{0});
    append_u32(result, 3);
    append_u32(result, 128);
    append_u32(result, 1);
    append_u32(result, static_cast<std::uint32_t>(links.size()));
    for (const MlkFixture& link : links) {
        append_u32(result, 0);
        append_fixed(result, link.target, 64);
        for (const std::int32_t value : {
                0, 0, 0, 0, 0, link.dest_x, link.dest_y, link.extra0, 1, 0}) {
            append_u32(result, static_cast<std::uint32_t>(value));
        }
    }
    set_u32(result, 8, static_cast<std::uint32_t>(result.size()));
    return result;
}

void add_map(MemoryResources& resources, const Bytes& mlk = make_mlk()) {
    Bytes ini;
    append_text(ini,
        "[BASE]\nWIDTH=64\nHEIGHT=48\nBACKGROUND=bg\nCELLFILE=cel\n"
        "[EXT]\nANIFILE=man\n");
    resources.add("map/test.map", nz(ini));
    resources.add("map/test.mlk", nz(mlk));
    resources.add("bg", Bytes{std::byte{0}});
    resources.add("cel", nz(make_cel()));
    resources.add("man", nz(make_man()));
}

void check_color(const dhsh::Image& image, std::uint32_t x, std::uint32_t y,
    unsigned red, unsigned green, unsigned blue, const std::string& message) {
    const std::size_t offset = (static_cast<std::size_t>(y) * image.width + x) * 4;
    check(image.rgba[offset] == static_cast<std::byte>(red)
            && image.rgba[offset + 1] == static_cast<std::byte>(green)
            && image.rgba[offset + 2] == static_cast<std::byte>(blue),
        message);
}

void test_idle_walk_transitions_select_the_state_animation() {
    dhsh::Character character({40, 48});
    character.set_animation(dhsh::EntityState::idle, dhsh::Direction::down,
        clip(0, 0, {pixel(10, 0, 0)}));
    character.set_animation(dhsh::EntityState::idle, dhsh::Direction::right,
        clip(0, 0, {pixel(20, 0, 0)}));
    character.set_animation(dhsh::EntityState::walk, dhsh::Direction::right,
        clip(0, 0, {pixel(30, 0, 0)}));

    check(character.state() == dhsh::EntityState::idle
            && character.direction() == dhsh::Direction::down,
        "a character must start idle without inventing a movement direction");
    check(character.current_frame() != nullptr
            && character.current_frame()->image.rgba[0] == std::byte{10},
        "the idle animation was not selected initially");

    character.move_by(1, 0);
    check(character.position().x == 41 && character.position().y == 48
            && character.state() == dhsh::EntityState::walk
            && character.direction() == dhsh::Direction::right,
        "a real position delta must enter Walk and select its direction");
    check(character.current_frame() != nullptr
            && character.current_frame()->image.rgba[0] == std::byte{30},
        "Walk did not select the walking animation");

    character.stop();
    check(character.position().x == 41 && character.position().y == 48
            && character.state() == dhsh::EntityState::idle
            && character.direction() == dhsh::Direction::right,
        "stopping must preserve position and facing while returning to Idle");
    check(character.current_frame() != nullptr
            && character.current_frame()->image.rgba[0] == std::byte{20},
        "stopping did not restore the idle animation for the current direction");
}

void test_eight_direction_vectors_match_action_and_mlk_directions() {
    struct Case {
        std::int32_t x;
        std::int32_t y;
        dhsh::Direction direction;
    };
    constexpr std::array cases = {
        Case{-9, 0, dhsh::Direction::left},
        Case{-9, 4, dhsh::Direction::left_down},
        Case{0, 4, dhsh::Direction::down},
        Case{9, 4, dhsh::Direction::right_down},
        Case{9, 0, dhsh::Direction::right},
        Case{9, -4, dhsh::Direction::right_up},
        Case{0, -4, dhsh::Direction::up},
        Case{-9, -4, dhsh::Direction::left_up},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto& expected = cases[index];
        check(dhsh::direction_from_vector(expected.x, expected.y) == expected.direction,
            "an eight-way movement vector selected the wrong action direction");
        check(dhsh::direction_from_mlk(static_cast<std::int32_t>(index))
                == expected.direction,
            "MLK extra0 does not match the confirmed action direction encoding");
    }
    check(!dhsh::direction_from_vector(0, 0).has_value(),
        "a zero vector must not invent a direction");
    check(!dhsh::direction_from_mlk(-1).has_value()
            && !dhsh::direction_from_mlk(8).has_value(),
        "invalid MLK facing values must be rejected");
}

void test_zero_movement_does_not_enter_walk() {
    dhsh::Character character({120, 160}, dhsh::Direction::left_up);
    character.move_by(0, 0);
    check(character.position().x == 120 && character.position().y == 160
            && character.direction() == dhsh::Direction::left_up
            && character.state() == dhsh::EntityState::idle,
        "a zero delta incorrectly switched an idle character to Walk");
    character.set_position({120, 160});
    check(character.state() == dhsh::EntityState::idle
            && character.direction() == dhsh::Direction::left_up,
        "setting an unchanged position altered state or facing");
}

void test_saturated_movement_uses_the_actual_displacement_direction() {
    dhsh::Character character(
        {std::numeric_limits<std::int32_t>::max(), 10}, dhsh::Direction::down);
    character.move_by(1, -1);
    check(character.position().x == std::numeric_limits<std::int32_t>::max()
            && character.position().y == 9
            && character.direction() == dhsh::Direction::up
            && character.state() == dhsh::EntityState::walk,
        "saturated X movement retained the requested diagonal instead of actual Up");

    character.set_position({std::numeric_limits<std::int32_t>::min(), 0});
    character.stop();
    character.move_by(-1, 0);
    check(character.position().x == std::numeric_limits<std::int32_t>::min()
            && character.position().y == 0
            && character.direction() == dhsh::Direction::up
            && character.state() == dhsh::EntityState::idle,
        "a fully saturated move changed position, facing, or state");
}

void test_negative_pixel_coordinates_use_floor_cell_division() {
    check(dhsh::cell_from_pixel(0) == 0 && dhsh::cell_from_pixel(15) == 0
            && dhsh::cell_from_pixel(16) == 1
            && dhsh::cell_from_pixel(-1) == -1
            && dhsh::cell_from_pixel(-16) == -1
            && dhsh::cell_from_pixel(-17) == -2
            && dhsh::cell_from_pixel(std::numeric_limits<std::int32_t>::min())
                == -134217728
            && dhsh::cell_from_pixel(std::numeric_limits<std::int32_t>::max())
                == 134217727,
        "pixel-to-cell conversion truncated a negative coordinate toward zero");
}

void test_npc_only_advances_local_animation() {
    dhsh::Entity npc({300, 320}, dhsh::Direction::right_down);
    npc.set_animation(dhsh::EntityState::idle, dhsh::Direction::right_down,
        clip(0, 0, {pixel(1, 2, 3), pixel(4, 5, 6)}));

    check(!npc.advance(79) && npc.current_frame_index() == 0,
        "NPC local animation advanced before its frame delay");
    check(npc.advance(1) && npc.current_frame_index() == 1,
        "NPC local animation did not advance to its second frame");
    check(npc.position().x == 300 && npc.position().y == 320
            && npc.direction() == dhsh::Direction::right_down
            && npc.state() == dhsh::EntityState::idle,
        "local NPC animation changed position, facing, or movement state");
    check(npc.current_frame() != nullptr
            && npc.current_frame()->image.rgba[0] == std::byte{4},
        "NPC animation did not expose its current local frame");
}

void test_mlk_spawn_is_cell_center_with_confirmed_facing() {
    dhsh::MlkLink link;
    link.dest_x = 6960;
    link.dest_y = 2128;
    link.extra0 = 1;
    const dhsh::EntityPosition spawn = dhsh::spawn_from_mlk(link);
    check(spawn.x == 6968 && spawn.y == 2136
            && spawn.x / 16 == 435 && spawn.y / 16 == 133,
        "MLK spawn must be the destination cell center, not its top-left");
    check(dhsh::direction_from_mlk(link.extra0) == dhsh::Direction::left_down,
        "the confirmed YingTianFu return facing was not preserved");
}

void test_avatar_frame_origin_subtracts_centered_canvas_anchor() {
    dhsh::Character character({6968, 2136}, dhsh::Direction::left_down);
    character.set_animation(dhsh::EntityState::idle, dhsh::Direction::left_down,
        clip(320, 240, {pixel(1, 1, 1)}));
    check(character.frame_origin().x == 6648 && character.frame_origin().y == 1896,
        "avatar canvas origin must use its centered anchor and logical feet position");
}

void test_frame_origin_combines_logical_position_and_current_anchor() {
    dhsh::Entity npc({300, 320}, dhsh::Direction::down);
    npc.set_animation(dhsh::EntityState::idle, dhsh::Direction::down,
        clip(-3, 7, {pixel(1, 1, 1), pixel(1, 1, 1)}));
    npc.advance(80);
    check(npc.frame_origin() == dhsh::EntityPosition{303, 313},
        "NPC feet position must subtract the current APG frame anchor");

    dhsh::Entity second_npc({1000, 800}, dhsh::Direction::down);
    second_npc.set_animation(dhsh::EntityState::idle, dhsh::Direction::down,
        clip(12, -9, {pixel(1, 1, 1)}));
    check(second_npc.frame_origin() == dhsh::EntityPosition{988, 809},
        "NPC anchor subtraction must use each frame's own signed offset");

    dhsh::Entity extreme_npc({-1, -1}, dhsh::Direction::down);
    extreme_npc.set_animation(dhsh::EntityState::idle, dhsh::Direction::down,
        clip(std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max(), {pixel(1, 1, 1)}));
    const dhsh::EntityPosition extreme_origin = extreme_npc.frame_origin();
    check(extreme_origin == dhsh::EntityPosition{
              std::numeric_limits<std::int32_t>::max(),
              std::numeric_limits<std::int32_t>::min()},
        "frame-anchor subtraction must saturate without overflowing int32; got "
            + std::to_string(extreme_origin.x) + "," + std::to_string(extreme_origin.y));
}

void test_map_scene_mixes_man_and_entities_by_depth_and_anchor() {
    MemoryResources resources;
    add_map(resources);
    dhsh::CachedImageProvider images(resources, [](std::span<const std::byte>) {
        dhsh::Image background;
        background.width = 64;
        background.height = 48;
        background.rgba.assign(64U * 48U * 4U, std::byte{0});
        for (std::size_t alpha = 3; alpha < background.rgba.size(); alpha += 4) {
            background.rgba[alpha] = std::byte{0xff};
        }
        return background;
    });
    GreenManProvider provider;
    dhsh::MapScene scene = dhsh::MapScene::load(resources, images, "test", {&provider});
    check(scene.mlk().links.size() == 1
            && scene.mlk().links.front().dest_x == 6960,
        "MapScene did not load the MAP sibling MLK");

    dhsh::Character player({1, 10}, dhsh::Direction::down);
    player.set_animation(dhsh::EntityState::idle, dhsh::Direction::down,
        clip(0, -10, {pixel(200, 0, 0)}));
    scene.set_player(std::move(player));

    dhsh::Entity npc({2, 30}, dhsh::Direction::down);
    npc.set_animation(dhsh::EntityState::idle, dhsh::Direction::down,
        clip(0, 10, {pixel(0, 0, 200), pixel(200, 200, 0)}));
    scene.add_npc(std::move(npc));

    dhsh::SoftwareRenderer renderer(64, 48);
    scene.render(renderer, 0, 0);
    check_color(renderer.target(), 1, 20, 0, 200, 0,
        "a player behind a MAN ground line must be drawn before that object");
    check_color(renderer.target(), 2, 20, 0, 0, 200,
        "an NPC in front of a MAN ground line must be drawn after that object");

    check(scene.advance(80), "MapScene did not advance the local NPC animation");
    check(scene.player() != nullptr
            && scene.player()->state() == dhsh::EntityState::idle
            && scene.npcs().size() == 1 && scene.npcs().front().current_frame_index() == 1,
        "MapScene animation advance changed entity state or skipped the NPC");
    scene.render(renderer, 0, 0);
    check_color(renderer.target(), 2, 20, 200, 200, 0,
        "MapScene did not render the NPC's current anchored frame");
}

void test_eight_direction_animations_load_lazily_and_stay_bounded() {
    dhsh::Character character({120, 160}, dhsh::Direction::left_down);
    std::size_t loads = 0;
    character.set_animation_loader(
        [&](dhsh::EntityState state, dhsh::Direction direction) {
            ++loads;
            const unsigned red = (state == dhsh::EntityState::idle ? 10U : 30U)
                + static_cast<unsigned>(direction);
            return clip(0, 0, {pixel(red, 0, 0)});
        });

    struct Movement {
        std::int32_t x;
        std::int32_t y;
        dhsh::Direction direction;
    };
    constexpr std::array movements = {
        Movement{-1, 0, dhsh::Direction::left},
        Movement{-1, 1, dhsh::Direction::left_down},
        Movement{0, 1, dhsh::Direction::down},
        Movement{1, 1, dhsh::Direction::right_down},
        Movement{1, 0, dhsh::Direction::right},
        Movement{1, -1, dhsh::Direction::right_up},
        Movement{0, -1, dhsh::Direction::up},
        Movement{-1, -1, dhsh::Direction::left_up},
    };
    const auto visit_all = [&] {
        for (const Movement& movement : movements) {
            character.move_by(movement.x, movement.y);
            check(character.direction() == movement.direction
                    && character.current_frame() != nullptr,
                "turning selected an empty Walk animation");
            const unsigned walk_red = 30U + static_cast<unsigned>(movement.direction);
            check(character.current_frame()->image.rgba[0] == static_cast<std::byte>(walk_red),
                "turning loaded the wrong Walk direction");
            character.stop();
            check(character.current_frame() != nullptr,
                "stopping after a turn selected an empty Idle animation");
            const unsigned idle_red = 10U + static_cast<unsigned>(movement.direction);
            check(character.current_frame()->image.rgba[0] == static_cast<std::byte>(idle_red),
                "stopping loaded the wrong Idle direction");
        }
    };
    visit_all();
    check(loads == 16,
        "eight directions must cache at most the sixteen Idle/Walk clips");
    visit_all();
    check(loads == 16, "revisiting a direction reloaded an already cached clip");
}

void test_failed_lazy_load_preserves_entity_state() {
    dhsh::Character character({120, 160}, dhsh::Direction::left_down);
    character.set_animation(dhsh::EntityState::idle, dhsh::Direction::left_down,
        clip(0, 0, {pixel(10, 0, 0)}));
    character.set_animation_loader(
        [&](dhsh::EntityState, dhsh::Direction) -> dhsh::AnimationClip {
            throw std::runtime_error("intentional animation load failure");
        });

    bool move_threw = false;
    try {
        character.move_by(1, 0);
    } catch (const std::runtime_error&) {
        move_threw = true;
    }
    check(move_threw, "a missing lazy Walk animation did not report its error");
    check(character.position() == dhsh::EntityPosition{120, 160}
            && character.direction() == dhsh::Direction::left_down
            && character.state() == dhsh::EntityState::idle
            && character.current_frame() != nullptr
            && character.current_frame()->image.rgba[0] == std::byte{10},
        "failed Walk loading left a moved entity without its previous valid frame");

    character.set_animation(dhsh::EntityState::walk, dhsh::Direction::right,
        clip(0, 0, {pixel(30, 0, 0)}));
    character.move_by(1, 0);
    bool stop_threw = false;
    try {
        character.stop();
    } catch (const std::runtime_error&) {
        stop_threw = true;
    }
    check(stop_threw, "a missing lazy Idle animation did not report its error");
    check(character.position() == dhsh::EntityPosition{121, 160}
            && character.direction() == dhsh::Direction::right
            && character.state() == dhsh::EntityState::walk
            && character.current_frame() != nullptr
            && character.current_frame()->image.rgba[0] == std::byte{30},
        "failed Idle loading discarded the previous valid Walk state");
}

void check_spawn_rejected(const Bytes& mlk, const Bytes* cel,
    std::string_view expected_error) {
    MemoryResources resources;
    add_map(resources, mlk);
    if (cel != nullptr) {
        resources.add("cel", nz(*cel));
    }
    dhsh::CachedImageProvider images(resources, [](std::span<const std::byte>) {
        dhsh::Image background;
        background.width = 64;
        background.height = 48;
        background.rgba.assign(64U * 48U * 4U, std::byte{0xff});
        return background;
    });
    GreenManProvider provider;
    dhsh::MapScene scene = dhsh::MapScene::load(resources, images, "test", {&provider});
    try {
        static_cast<void>(dhsh::find_local_spawn(scene));
    } catch (const std::exception& error) {
        check(std::string_view(error.what()).find(expected_error)
                != std::string_view::npos,
            "confirmed spawn rejected for an unexpected reason: "
                + std::string(error.what()));
        return;
    }
    throw std::runtime_error("invalid confirmed spawn was accepted or fell back");
}

void test_invalid_confirmed_spawn_does_not_fall_back_to_another_link() {
    {
        MemoryResources resources;
        add_map(resources, make_mlk({MlkFixture{"YTF_YaMen.map", 0, 0, 1}}));
        dhsh::CachedImageProvider images(resources, [](std::span<const std::byte>) {
            dhsh::Image background;
            background.width = 64;
            background.height = 48;
            background.rgba.assign(64U * 48U * 4U, std::byte{0xff});
            return background;
        });
        GreenManProvider provider;
        dhsh::MapScene scene = dhsh::MapScene::load(
            resources, images, "test", {&provider});
        const dhsh::LocalSpawn spawn = dhsh::find_local_spawn(scene);
        check(spawn.position == dhsh::EntityPosition{8, 8}
                && spawn.direction == dhsh::Direction::left_down,
            "walkable-cell spawn fixture did not isolate validation branches");
    }

    check_spawn_rejected(make_mlk({
        MlkFixture{"YTF_YaMen.map", 0, 0, 8},
        MlkFixture{"AnotherGate.map", 0, 0, 1},
    }), nullptr, "invalid facing");
    Bytes blocked_cel = make_cel();
    blocked_cel[24] = std::byte{0x80};
    check_spawn_rejected(make_mlk({
        MlkFixture{"YTF_YaMen.map", 0, 0, 1},
        MlkFixture{"AnotherGate.map", 16, 0, 1},
    }), &blocked_cel, "not on a walkable cell");
    check_spawn_rejected(make_mlk({
        MlkFixture{"AnotherGate.map", 0, 0, 1},
    }), nullptr, "no confirmed YTF_YaMen.map spawn");
}

dhsh::MapScene make_network_test_scene(
    MemoryResources& resources, dhsh::CachedImageProvider& images) {
    add_map(resources);
    return dhsh::MapScene::load(resources, images, "test");
}

dhsh::WorldObject network_object(
    std::uint32_t id, std::uint32_t shape, dhsh::EntityPosition position) {
    dhsh::WorldObject object;
    object.object_id = id;
    object.kind = dhsh::WorldObjectKind::npc;
    object.shape = shape;
    object.position = position;
    object.direction = dhsh::Direction::left_down;
    return object;
}

void test_keyed_network_npc_create_update_and_remove() {
    MemoryResources resources;
    dhsh::CachedImageProvider images(resources, [](std::span<const std::byte>) {
        dhsh::Image background;
        background.width = 64;
        background.height = 48;
        background.rgba.assign(64U * 48U * 4U, std::byte{0xff});
        return background;
    });
    dhsh::MapScene scene = make_network_test_scene(resources, images);

    check(scene.upsert_network_npc(network_object(42, 10051, {16, 16}), resources),
        "initial keyed NPC upsert failed");
    check(scene.npcs().size() == 1 && scene.find_network_npc(42) != nullptr,
        "initial keyed NPC was not visible in the scene");

    dhsh::WorldObject updated = network_object(42, 10040, {32, 40});
    updated.direction = dhsh::Direction::right;
    check(scene.upsert_network_npc(updated, resources),
        "same-ID keyed NPC update failed");
    check(scene.npcs().size() == 1, "same-ID update duplicated the scene NPC");
    const dhsh::Entity* entity = scene.find_network_npc(42);
    check(entity != nullptr && entity->position() == dhsh::EntityPosition{32, 40}
            && entity->direction() == dhsh::Direction::right,
        "same-ID update did not replace position and direction");

    dhsh::WorldObject invalid = updated;
    invalid.shape.reset();
    bool rejected = false;
    try {
        scene.upsert_network_npc(invalid, resources);
    } catch (const dhsh::ResourceError&) {
        rejected = true;
    }
    check(rejected && scene.find_network_npc(42)->position()
            == dhsh::EntityPosition{32, 40},
        "failed replacement destroyed the previous valid NPC");

    check(scene.upsert_network_npc(network_object(43, 10093, {48, 48}), resources),
        "second keyed NPC upsert failed");
    check(scene.remove_network_npc(42), "exact keyed NPC removal failed");
    check(!scene.remove_network_npc(42), "repeated keyed removal reported success");
    check(scene.find_network_npc(42) == nullptr && scene.npcs().size() == 1
            && scene.find_network_npc(43) != nullptr
            && scene.find_network_npc(43)->position() == dhsh::EntityPosition{48, 48},
        "keyed removal corrupted the remaining NPC or its index");
}

void test_network_npc_lazy_failures_respect_budget_and_preserve_scene() {
    MemoryResources resources;
    dhsh::CachedImageProvider images(resources, [](std::span<const std::byte>) {
        dhsh::Image background;
        background.width = 64;
        background.height = 48;
        background.rgba.assign(64U * 48U * 4U, std::byte{0xff});
        return background;
    });
    dhsh::MapScene scene = make_network_test_scene(resources, images);
    scene.upsert_network_npc(network_object(100, 10051, {16, 16}), resources);
    scene.upsert_network_npc(network_object(101, 10040, {32, 32}), resources);
    scene.upsert_network_npc(network_object(102, 10093, {48, 48}), resources);
    resources.requests.clear(); // Exclude MAP/MLK/CEL/MAN setup queries.

    check(scene.visible_npcs_need_preload(0, 0, 64, 48, 1.0),
        "new visible NPCs did not need lazy loading");
    scene.preload_visible_npcs(0, 0, 64, 48, 1.0, 2);
    check(resources.requests.size() == 16,
        "lazy NPC loading did not respect the two-entity viewport budget; requests="
            + std::to_string(resources.requests.size()));
    check(scene.npcs().size() == 3
            && scene.find_network_npc(100) != nullptr
            && scene.find_network_npc(101) != nullptr
            && scene.find_network_npc(102) != nullptr,
        "failed APG resources removed or replaced other networked NPCs");
    check(scene.visible_npcs_need_preload(0, 0, 64, 48, 1.0),
        "the entity outside the first preload budget was forgotten");

    scene.preload_visible_npcs(0, 0, 64, 48, 1.0, 2);
    check(resources.requests.size() == 24,
        "the remaining NPC was not attempted exactly once");
    check(!scene.visible_npcs_need_preload(0, 0, 64, 48, 1.0),
        "failed resources were not settled after their single attempt");
    scene.preload_visible_npcs(0, 0, 64, 48, 1.0, 2);
    check(resources.requests.size() == 24, "failed NPC resources were retried");
    for (const std::string& request : resources.requests) {
        check(!request.starts_with("10009/"),
            "lazy NPC failure fell back to the deleted test model");
    }
}

struct TempNpcReplay {
    TempNpcReplay() {
        path = std::filesystem::current_path() / "dhsh_test_npc_replay.dhr1";
        Bytes bytes;
        append_text(bytes, "DHR1");
        Bytes payload(159, std::byte{0});
        set_u32(payload, 0x30, 42);
        payload[0x34] = std::byte{0x53};
        payload[0x35] = std::byte{0x27};
        set_u32(payload, 0x36, 441);
        set_u32(payload, 0x3a, 134);
        payload[0x3e] = std::byte{1};
        payload[0x3f] = std::byte{3};
        const auto append_record = [&bytes](std::uint32_t elapsed,
            std::uint16_t command, const Bytes& payload) {
            append_u32(bytes, elapsed);
            bytes.push_back(static_cast<std::byte>(command & 0xffU));
            bytes.push_back(static_cast<std::byte>(command >> 8));
            bytes.push_back(std::byte{0});
            bytes.push_back(std::byte{0});
            append_u32(bytes, static_cast<std::uint32_t>(payload.size()));
            bytes.insert(bytes.end(), payload.begin(), payload.end());
        };
        append_record(0, 0x301e, payload);
        payload[0x3e] = std::byte{4};
        set_u32(payload, 0x36, 442);
        append_record(20, 0x301e, payload);
        append_record(25, 0x303f, {});
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
        check(output.good(), "cannot create NPC replay fixture");
    }
    ~TempNpcReplay() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
    std::filesystem::path path;
};

void test_replay_driver_uses_recorded_clock_and_routes_remove_events() {
    TempNpcReplay file;
    const dhsh::ProtocolReplay replay = dhsh::ProtocolReplay::load(file.path);
    MemoryResources resources;
    dhsh::CachedImageProvider images(resources, [](std::span<const std::byte>) {
        dhsh::Image background;
        background.width = 64;
        background.height = 48;
        background.rgba.assign(64U * 48U * 4U, std::byte{0xff});
        return background;
    });
    dhsh::MapScene scene = make_network_test_scene(resources, images);
    dhsh::NpcReplayDriver driver(replay, scene, resources);

    check(driver.advance_to(0) && scene.npcs().size() == 1
            && driver.next_message_index() == 1 && !driver.finished(),
        "replay did not create exactly the records due at time zero");
    const dhsh::Entity* initial = scene.find_network_npc(42);
    check(initial != nullptr && initial->position() == dhsh::EntityPosition{7064, 2152}
            && initial->direction() == dhsh::Direction::left_down,
        "replay upsert did not preserve the replicated transform");
    check(!driver.advance_to(19) && driver.next_message_index() == 1,
        "replay applied a future record early");
    check(driver.advance_to(20) && scene.npcs().size() == 1
            && scene.find_network_npc(42)->direction() == dhsh::Direction::right
            && scene.find_network_npc(42)->position() == dhsh::EntityPosition{7080, 2152},
        "same-ID replay update did not replace direction and position");
    check(!driver.advance_to(25) && driver.finished()
            && driver.next_message_index() == 3 && driver.ignored_count() == 1,
        "replay did not ignore unrelated messages and finish at end-of-stream");
    check(driver.upsert_count() == 2, "replay upsert accounting is incorrect");

    check(driver.apply(dhsh::ObjectRemove{42}) && scene.npcs().empty()
            && driver.removal_count() == 1,
        "ObjectRemove was not routed to the keyed scene and object store");
    check(!driver.apply(dhsh::ObjectRemove{42}) && driver.removal_count() == 1,
        "repeated ObjectRemove changed the scene or accounting");

    scene.upsert_network_npc(network_object(42, 10051, {16, 16}), resources);
    scene.preload_visible_npcs(0, 0, 64, 48, 1.0);
    for (const std::string& request : resources.requests) {
        check(!request.starts_with("10009/"),
            "replay-driven NPC loading used a fallback shape");
    }
}

struct TempChatReplay {
    TempChatReplay() {
        path = std::filesystem::current_path() / "dhsh_test_chat_replay.dhr1";
        Bytes bytes;
        append_text(bytes, "DHR1");
        const auto append_record = [&bytes](std::uint32_t elapsed,
            std::uint16_t command, const Bytes& payload) {
            append_u32(bytes, elapsed);
            bytes.push_back(static_cast<std::byte>(command & 0xffU));
            bytes.push_back(static_cast<std::byte>(command >> 8));
            bytes.push_back(std::byte{0});
            bytes.push_back(std::byte{0});
            append_u32(bytes, static_cast<std::uint32_t>(payload.size()));
            bytes.insert(bytes.end(), payload.begin(), payload.end());
        };
        Bytes payload(144, std::byte{0});
        set_u32(payload, 4, 5);
        constexpr std::string_view sender = "tester";
        for (std::size_t index = 0; index < sender.size(); ++index) {
            payload[26 + index] = static_cast<std::byte>(sender[index]);
        }
        append_text(payload, "TASK6_CHAT");
        payload.push_back(std::byte{0});
        append_record(0, 0x303f, payload);
        append_record(10, 0x303f, {});
        append_record(20, 0xffff, {});
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
        check(output.good(), "cannot create chat replay fixture");
    }
    ~TempChatReplay() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
    std::filesystem::path path;
};

void test_replay_driver_routes_valid_chat_on_the_recorded_clock() {
    TempChatReplay file;
    const dhsh::ProtocolReplay replay = dhsh::ProtocolReplay::load(file.path);
    MemoryResources resources;
    dhsh::CachedImageProvider images(resources, [](std::span<const std::byte>) {
        dhsh::Image background;
        background.width = 64;
        background.height = 48;
        background.rgba.assign(64U * 48U * 4U, std::byte{0xff});
        return background;
    });
    dhsh::MapScene scene = make_network_test_scene(resources, images);
    dhsh::ChatModel chat;
    dhsh::NpcReplayDriver driver(replay, scene, resources, nullptr, &chat);

    check(driver.advance_to(0) && chat.visible_messages().size() == 1
            && chat.visible_messages().front().channel == 5
            && chat.visible_messages().front().sender == "tester"
            && chat.visible_messages().front().spans.front().text == "TASK6_CHAT"
            && driver.chat_count() == 1 && driver.next_message_index() == 1,
        "valid 0x303f did not enter the shared model at its recorded time");
    check(!driver.advance_to(9) && driver.next_message_index() == 1,
        "chat replay applied a future record early");
    check(!driver.advance_to(10) && driver.ignored_count() == 1
            && driver.chat_count() == 1,
        "invalid chat was not ignored or changed chat accounting");
    check(!driver.advance_to(20) && driver.finished()
            && driver.next_message_index() == 3 && driver.ignored_count() == 2
            && chat.visible_messages().size() == 1 && driver.chat_count() == 1,
        "unrelated commands changed chat or replay completion semantics");
}

void test_network_npc_uses_supplied_shape_without_fallback() {
    MemoryResources resources;
    dhsh::WorldObject object;
    object.object_id = 42;
    object.kind = dhsh::WorldObjectKind::npc;
    object.shape = 10051;
    object.position = {7064, 2152};
    object.direction = dhsh::Direction::right_down;

    dhsh::Entity npc = dhsh::make_network_npc(object, resources);
    check(npc.position() == object.position && npc.direction() == object.direction,
        "network NPC construction changed its replicated position or facing");
    npc.advance(0);
    check(npc.current_frame() == nullptr && npc.current_frame_count() == 0,
        "an NPC without resources unexpectedly produced an animation frame");
    check(!resources.requests.empty(), "the network NPC did not request its own shape");
    for (const std::string& request : resources.requests) {
        check(request.starts_with("10051/"),
            "network NPC animation lookup escaped its replicated shape: " + request);
        check(!request.starts_with("10009/"),
            "network NPC animation lookup fell back to the deleted test NPC");
    }
}

Bytes read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    check(input.good(), "cannot open real entity resource: " + path.string());
    const auto end = input.tellg();
    check(end >= 0, "cannot size real entity resource: " + path.string());
    Bytes data(static_cast<std::size_t>(end));
    input.seekg(0, std::ios::beg);
    if (!data.empty()) {
        input.read(reinterpret_cast<char*>(data.data()),
            static_cast<std::streamsize>(data.size()));
    }
    check(input.good(), "cannot read real entity resource: " + path.string());
    return data;
}

class CacheResources final : public dhsh::ResourceProvider {
public:
    explicit CacheResources(std::filesystem::path root) : root_(std::move(root)) {
    }

    Bytes bytes(std::string_view path) override {
        const auto resolved = resolve(path);
        check(resolved.has_value(), "cached image not found: " + std::string(path));
        return read_file(*resolved);
    }

    bool exists(std::string_view path) const override {
        return resolve(path).has_value();
    }

private:
    std::optional<std::filesystem::path> resolve(std::string_view path) const {
        const std::string relative = dhsh::PakResourceProvider::normalize_logical_path(path);
        if (relative.empty() || relative == ".." || relative.rfind("../", 0) == 0
            || relative.find("/../") != std::string::npos
            || relative.ends_with("/..") || relative.find(':') != std::string::npos) {
            return std::nullopt;
        }
        std::error_code error;
        std::filesystem::path candidate = root_ / std::filesystem::path(relative);
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate;
        }
        candidate.replace_extension(".png");
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate;
        }
        return std::nullopt;
    }

    std::filesystem::path root_;
};

void write_ppm(const std::filesystem::path& path, const dhsh::Image& image) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << "P6\n" << image.width << ' ' << image.height << "\n255\n";
    for (std::size_t offset = 0; offset < image.rgba.size(); offset += 4) {
        output.write(reinterpret_cast<const char*>(image.rgba.data() + offset), 3);
    }
    check(output.good(), "cannot write entity scene PPM: " + path.string());
}

std::uint64_t rgb_fnv1a64(const dhsh::Image& image) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::size_t offset = 0; offset < image.rgba.size(); offset += 4) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            hash ^= std::to_integer<unsigned>(image.rgba[offset + channel]);
            hash *= 1099511628211ULL;
        }
    }
    return hash;
}

int real_main(const std::filesystem::path& shdata,
    const std::filesystem::path& cache,
    const std::optional<std::filesystem::path>& screenshot) {
    dhsh::PakResourceProvider resources(
        shdata, {"config.pak", "map.pak", "player.pak", "npc.pak"});
    CacheResources cache_resources(cache);
    dhsh::CachedImageProvider images(cache_resources);
    dhsh::MapScene scene = dhsh::MapScene::load(resources, images, "YingTianFu");

    const dhsh::LocalSpawn spawn = dhsh::find_local_spawn(scene);
    check(spawn.position.x == 6968 && spawn.position.y == 2136
            && spawn.direction == dhsh::Direction::left_down,
        "the confirmed MLK spawn changed position or facing");
    const dhsh::AvatarCatalog catalog(read_file(shdata / "perinfo.pak"));
    scene.set_player(dhsh::make_local_character(resources, catalog, spawn));
    check(scene.player()->frame_origin().x == spawn.position.x - 320
            && scene.player()->frame_origin().y == spawn.position.y - 240,
        "real avatar canvas anchor is not centered on the MLK spawn");

    dhsh::WorldObject object;
    object.kind = dhsh::WorldObjectKind::npc;
    object.shape = 10051;
    object.position = {7064, 2152};
    object.direction = dhsh::Direction::right_down;
    dhsh::Entity network_npc = dhsh::make_network_npc(object, resources);
    network_npc.advance(0);
    check(network_npc.position() == object.position
            && network_npc.direction() == object.direction
            && network_npc.current_frame() != nullptr
            && network_npc.current_frame_count() > 0,
        "real network NPC APG did not produce the expected replicated animation");
    check(network_npc.current_frame()->anchor_x == 27
            && network_npc.current_frame()->anchor_y == 97,
        "10051/10/3 APG (133,113) must become runtime anchor (160-133,210-113)");
    scene.add_npc(std::move(network_npc));
    check(scene.npcs().size() == 1, "the network NPC was not added to the scene");
    const dhsh::Entity& npc = scene.npcs().front();
    const dhsh::EntityPosition npc_origin = npc.frame_origin();
    check(npc_origin.x == object.position.x - npc.current_frame()->anchor_x
            && npc_origin.y == object.position.y - npc.current_frame()->anchor_y,
        "real NPC APG anchor was not subtracted from its logical position");

    dhsh::SoftwareRenderer renderer(800, 600);
    scene.render(renderer, spawn.position.x - 400, spawn.position.y - 300);
    const std::uint64_t viewport_hash = rgb_fnv1a64(renderer.target());
    if (screenshot.has_value()) {
        write_ppm(*screenshot, renderer.target());
    }
    // 1.50.42 baseline: YingTianFu background changed from YingTianFu_10Year.jpg
    // to YingTianFu_XiaXue.jpg (old 1.50.22 hash was 0xa200d645cfe3166c).
    check(viewport_hash == 0x7419ee271a20ca1cULL,
        "final production entity viewport pixels differ from the verified baseline: "
            + std::to_string(viewport_hash));

    struct Movement {
        std::int32_t x;
        std::int32_t y;
        dhsh::Direction direction;
    };
    constexpr std::array movements = {
        Movement{-1, 0, dhsh::Direction::left},
        Movement{-1, 1, dhsh::Direction::left_down},
        Movement{0, 1, dhsh::Direction::down},
        Movement{1, 1, dhsh::Direction::right_down},
        Movement{1, 0, dhsh::Direction::right},
        Movement{1, -1, dhsh::Direction::right_up},
        Movement{0, -1, dhsh::Direction::up},
        Movement{-1, -1, dhsh::Direction::left_up},
    };
    for (const Movement& movement : movements) {
        scene.player()->move_by(movement.x, movement.y);
        check(scene.player()->direction() == movement.direction
                && scene.player()->current_frame() != nullptr,
            "real avatar Walk disappeared after turning");
        scene.player()->stop();
        check(scene.player()->current_frame() != nullptr,
            "real avatar Idle disappeared after turning");
    }

    std::cout << "REAL spawn=" << spawn.position.x << ',' << spawn.position.y
              << " facing=" << static_cast<unsigned>(spawn.direction)
              << " player_origin=" << spawn.position.x - 320 << ','
              << spawn.position.y - 240
              << " npc_position=" << object.position.x << ',' << object.position.y
              << " npc_origin=" << npc_origin.x << ',' << npc_origin.y
              << " npc_frames=" << npc.current_frame_count()
              << " viewport_rgb_fnv1a64=" << std::hex << viewport_hash << std::dec
              << " eight_direction_turns=8\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if ((argc == 4 || argc == 5) && std::string_view(argv[1]) == "--real") {
        try {
            const std::optional<std::filesystem::path> screenshot = argc == 5
                ? std::optional<std::filesystem::path>(argv[4])
                : std::nullopt;
            return real_main(argv[2], argv[3], screenshot);
        } catch (const std::exception& error) {
            std::cerr << "real entity verification failed: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc != 1) {
        return 2;
    }
    const std::vector<std::pair<std::string_view, std::function<void()>>> tests = {
        {"Idle/Walk state animations", test_idle_walk_transitions_select_the_state_animation},
        {"eight-way vectors and MLK directions", test_eight_direction_vectors_match_action_and_mlk_directions},
        {"zero movement remains idle", test_zero_movement_does_not_enter_walk},
        {"saturated movement actual direction", test_saturated_movement_uses_the_actual_displacement_direction},
        {"negative pixel floor cell division", test_negative_pixel_coordinates_use_floor_cell_division},
        {"NPC local animation only", test_npc_only_advances_local_animation},
        {"MLK spawn cell center and facing", test_mlk_spawn_is_cell_center_with_confirmed_facing},
        {"avatar centered canvas anchor", test_avatar_frame_origin_subtracts_centered_canvas_anchor},
        {"entity frame anchors", test_frame_origin_combines_logical_position_and_current_anchor},
        {"MapScene MAN/entity depth and anchors", test_map_scene_mixes_man_and_entities_by_depth_and_anchor},
        {"lazy bounded eight-direction animation cache", test_eight_direction_animations_load_lazily_and_stay_bounded},
        {"failed lazy load preserves entity state", test_failed_lazy_load_preserves_entity_state},
        {"invalid confirmed spawn has no fallback", test_invalid_confirmed_spawn_does_not_fall_back_to_another_link},
        {"keyed network NPC lifecycle", test_keyed_network_npc_create_update_and_remove},
        {"network NPC lazy failures are bounded", test_network_npc_lazy_failures_respect_budget_and_preserve_scene},
        {"NPC replay clock and event routing", test_replay_driver_uses_recorded_clock_and_routes_remove_events},
        {"chat replay clock and model routing", test_replay_driver_routes_valid_chat_on_the_recorded_clock},
        {"network NPC direct shape has no fallback", test_network_npc_uses_supplied_shape_without_fallback},
    };
    bool passed = true;
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << "PASS: " << name << '\n';
        } catch (const std::exception& error) {
            std::cerr << "FAIL: " << name << ": " << error.what() << '\n';
            passed = false;
        }
    }
    return passed ? 0 : 1;
}
