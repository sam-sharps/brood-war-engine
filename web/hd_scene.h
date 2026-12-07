#pragma once

// Consumed by the WebGL HD2 compositor and the local art inventory tool.
// Five header words, then one packed terrain/creep index per tile and eight
// words per image: type, frame/phase, center x/y, flip, fog, team RGB, modifier.
template<class Renderer>
void build_hd_scene(Renderer& r, int left, int top, int width, int height,
                    bool with_tiles, std::vector<int32_t>& hd_commands) {
    if (left < 0 || top < 0 || width < 1 || height < 1 ||
        left + width > int(r.game_st.map_width) || top + height > int(r.game_st.map_height))
        throw std::runtime_error("Invalid Remastered viewport");
    r.screen_pos = {left, top};
    r.view_width = r.screen_width = width;
    r.view_height = r.screen_height = height;
    auto tiles = r.screen_tile_bounds();
    hd_commands = {int(tiles.from.x), int(tiles.from.y),
        with_tiles ? int(tiles.to.x - tiles.from.x) : 0,
        with_tiles ? int(tiles.to.y - tiles.from.y) : 0, 0};
    if (with_tiles) {
        for (size_t y = tiles.from.y; y < tiles.to.y; ++y)
            for (size_t x = tiles.from.x; x < tiles.to.x; ++x) {
                auto [id, edge] = r.tile_art(x, y);
                hd_commands.push_back(int(id | (edge << 16)));
            }
    }
    r.visit_visible_sprites([&](const bwgame::sprite_t* sprite) {
        const auto fog = r.sprite_fog(sprite);
        const auto color = r.st.players[sprite->owner].color;
        if (color >= r.img.player_minimap_colors.size()) throw std::runtime_error("Unknown HD team color");
        const auto* rgb = &r.tileset_img.wpe[4 * r.img.player_minimap_colors[color]];
        for (auto* image : bwgame::ptr(bwgame::reverse(sprite->images))) {
            if (r.i_flag(image, bwgame::image_t::flag_hidden)) continue;
            auto center = r.get_image_center_map_position(image);
            if (r.i_flag(image, bwgame::image_t::flag_y_frozen)) {
                center.y = image->frozen_y_value - int(image->grp->frames.at(image->frame_index).offset.y)
                    + int(image->grp->height / 2);
            }
            // Sprite origins may be beyond the canvas while their image still overlaps it.
            if (center.x < left - 256 || center.x > left + width + 256) continue;
            // Cloak transitions, warp textures and warp flashes have an
            // iscript phase independent of the sprite's animation frame.
            int frame = int(image->frame_index);
            if (image->modifier == 2 || image->modifier == 4 ||
                image->modifier == 12 || image->modifier == 17)
                frame |= int(image->modifier_data1) << 16;
            hd_commands.insert(hd_commands.end(), {int(image->image_type->id), frame, center.x, center.y,
                int(r.i_flag(image, bwgame::image_t::flag_horizontally_flipped)), int(fog),
                (rgb[0] << 16) | (rgb[1] << 8) | rgb[2], int(image->modifier)});
            ++hd_commands[4];
        }
    });
}
