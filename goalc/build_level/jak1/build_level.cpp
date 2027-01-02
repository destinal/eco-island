#include "build_level.h"

#include "common/util/gltf_util.h"

#include "decompiler/extractor/extractor_util.h"
#include "decompiler/level_extractor/BspHeader.h"
#include "decompiler/level_extractor/extract_collide_frags.h"
#include "decompiler/level_extractor/extract_level.h"
#include "decompiler/level_extractor/extract_merc.h"
#include "goalc/build_level/collide/jak1/collide_bvh.h"
#include "goalc/build_level/collide/jak1/collide_pack.h"
#include "goalc/build_level/common/Tfrag.h"
#include "goalc/build_level/jak1/Entity.h"
#include "goalc/build_level/jak1/FileInfo.h"
#include "goalc/build_level/jak1/LevelFile.h"

#include "fmt/ranges.h"
#include "third-party/stb_image/stb_image.h"

namespace jak1 {
bool run_build_level(const std::string& input_file,
                     const std::string& bsp_output_file,
                     const std::string& output_prefix,
                     bool gen_fr3) {
  auto level_json = parse_commented_json(
      file_util::read_text_file(file_util::get_file_path({input_file})), input_file);
  LevelFile file{};                 // GOAL level file
  tfrag3::Level pc_level;           // PC level file
  gltf_util::TexturePool tex_pool;  // pc level texture pool

  // process input mesh from blender
  gltf_mesh_extract::Input mesh_extract_in;
  mesh_extract_in.filename =
      file_util::get_file_path({level_json.at("gltf_file").get<std::string>()});
  mesh_extract_in.auto_wall_enable = level_json.value("automatic_wall_detection", true);
  mesh_extract_in.double_sided_collide = level_json.at("double_sided_collide").get<bool>();
  mesh_extract_in.auto_wall_angle = level_json.value("automatic_wall_angle", 30.0);
  mesh_extract_in.tex_pool = &tex_pool;
  gltf_mesh_extract::Output mesh_extract_out;
  gltf_mesh_extract::extract(mesh_extract_in, mesh_extract_out);

  // add stuff to the GOAL level structure
  file.info = make_file_info_for_level(fs::path(input_file).filename().string());
  // all vis
  // drawable trees
  // pat
  // texture remap
  // texture ids
  // unk zero
  // name
  file.name = level_json.at("long_name").get<std::string>();
  ASSERT_MSG(file.name.size() <= 10,
             fmt::format("long_name over 10 characters ({} characters): '{}'", file.name.size(),
                         file.name));
  // nick
  file.nickname = level_json.at("nickname").get<std::string>();
  // vis infos
  // actors
  std::vector<u32> aid_list;
  std::vector<EntityActor> actors;
  auto dts = decompiler::DecompilerTypeSystem(GameVersion::Jak1);
  dts.parse_type_defs({"decompiler", "config", "jak1", "all-types.gc"});
  add_actors_from_json(level_json.at("actors"), actors, level_json.value("base_id", 1234), dts);
  std::ranges::sort(actors, [](auto& a, auto& b) { return a.aid < b.aid; });
  for (auto& actor : actors) {
    aid_list.push_back(actor.aid);
  }
  auto duplicate_actors =
      std::ranges::adjacent_find(actors, [](auto& a, auto& b) { return a.aid == b.aid; });
  ASSERT_MSG(duplicate_actors == actors.end(),
             fmt::format("Actor IDs must be unique. Found at least two actors with ID {}",
                         duplicate_actors->aid));
  file.actors = std::move(actors);
  // ambients
  std::vector<EntityAmbient> ambients;
  add_ambients_from_json(level_json.at("ambients"), ambients, level_json.value("base_id", 12345),
                         dts);
  file.ambients = std::move(ambients);
  auto& ambient_drawable_tree = file.drawable_trees.ambients.emplace_back();
  (void)ambient_drawable_tree;
  // cameras
  if (level_json.contains("cameras")) {
    std::vector<EntityCamera> cameras;
    add_cameras_from_json(
        level_json.at("cameras"), cameras,
        std::max(level_json.value("base_id", 2345), (int)*std::ranges::max_element(aid_list)), dts);
    std::ranges::sort(cameras, [](auto& a, auto& b) { return a.aid < b.aid; });
    for (auto& cam : cameras) {
      aid_list.push_back(cam.aid);
    }
    std::ranges::sort(aid_list, [](auto& a, auto& b) { return a < b; });
    auto duplicate_cams =
        std::ranges::adjacent_find(cameras, [](auto& a, auto& b) { return a.aid == b.aid; });
    ASSERT_MSG(
        duplicate_cams == cameras.end(),
        fmt::format("Actor IDs must be unique. Found at least two camera entities with ID {}",
                    duplicate_cams->aid));
    auto duplicate_aids =
        std::ranges::adjacent_find(aid_list, [](auto& a, auto& b) { return a == b; });
    ASSERT_MSG(duplicate_aids == aid_list.end(),
               fmt::format("Actor IDs must be unique. Found one actor and camera entity with ID {}",
                           *duplicate_aids));
    file.cameras = std::move(cameras);
  }
  // nodes
  // boxes
  // subdivs
  // adgifs
  // actor birth
  for (size_t i = 0; i < file.actors.size(); i++) {
    file.actor_birth_order.push_back(i);
  }
  // split box

  // add stuff to the PC level structure
  pc_level.level_name = file.name;

  // TFRAG
  file.drawable_trees.tfrags.emplace_back("drawable-tree-tfrag", "drawable-inline-array-tfrag");
  file.drawable_trees.tfrags.emplace_back("drawable-tree-trans-tfrag",
                                          "drawable-inline-array-trans-tfrag");

  tfrag_from_gltf(mesh_extract_out.tfrag, pc_level.tfrag_trees[0]);

  // TIE
  if (!mesh_extract_out.tie.base_draws.empty()) {
    file.drawable_trees.ties.emplace_back();
    tie_from_gltf(mesh_extract_out.tie, pc_level.tie_trees[0]);
  }

  // TEXTURE
  pc_level.textures = std::move(tex_pool.textures_by_idx);

  // COLLIDE
  if (mesh_extract_out.collide.faces.empty()) {
    lg::error("No collision geometry was found");
  } else {
    auto& collide_drawable_tree = file.drawable_trees.collides.emplace_back();
    collide_drawable_tree.bvh = collide::construct_collide_bvh(mesh_extract_out.collide.faces);
    collide_drawable_tree.packed_frags = pack_collide_frags(collide_drawable_tree.bvh.frags.frags);
    // for collision renderer
    for (auto& face : mesh_extract_out.collide.faces) {
      math::Vector4f verts[3];
      for (int i = 0; i < 3; i++) {
        verts[i].x() = face.v[i].x();
        verts[i].y() = face.v[i].y();
        verts[i].z() = face.v[i].z();
        verts[i].w() = 1.f;
      }
      tfrag3::CollisionMesh::Vertex out_verts[3];
      decompiler::set_vertices_for_tri(out_verts, verts);
      for (auto& out : out_verts) {
        out.pat = face.pat.val;
        pc_level.collision.vertices.push_back(out);
      }
    }
  }

  auto sky_name = level_json.value("sky", "none");
  auto texture_remap = level_json.value("tex_remap", "none");
  auto tpages = level_json.value("tpages", std::vector<u32>({}));

  // Add textures and models
  // TODO remove hardcoded config settings
  if (gen_fr3 && ((level_json.contains("art_groups") && !level_json.at("art_groups").empty()) ||
                  (level_json.contains("textures") && !level_json.at("textures").empty()))) {
    lg::info("Looking for ISO path...");
    const auto iso_folder = file_util::get_iso_dir_for_game(GameVersion::Jak1);
    lg::info("Found ISO path: {}", iso_folder.string());

    if (iso_folder.empty() || !fs::exists(iso_folder)) {
      lg::warn("Could not locate ISO path!");
      return false;
    }

    // Look for iso build info if it's available, otherwise default to ntsc_v1
    const auto version_info = get_version_info_or_default(iso_folder);

    decompiler::Config config;
    try {
      config = decompiler::read_config_file(
          file_util::get_jak_project_dir() / "decompiler/config/jak1/jak1_config.jsonc",
          version_info.decomp_config_version,
          R"({"decompile_code": false, "find_functions": false, "levels_extract": true, "allowed_objects": [], "save_texture_pngs": false})");
    } catch (const std::exception& e) {
      lg::error("Failed to parse config: {}", e.what());
      return false;
    }

    std::vector<fs::path> dgos, objs;
    for (const auto& dgo_name : config.dgo_names) {
      dgos.push_back(iso_folder / dgo_name);
    }

    for (const auto& obj_name : config.object_file_names) {
      objs.push_back(iso_folder / obj_name);
    }

    decompiler::ObjectFileDB db(dgos, fs::path(config.obj_file_name_map_file), objs, {}, {}, {},
                                config);

    // need to process link data for tpages
    db.process_link_data(config);

    decompiler::TextureDB tex_db;
    auto textures_out = file_util::get_jak_project_dir() / "decompiler_out/jak1/textures";
    file_util::create_dir_if_needed(textures_out);
    db.process_tpages(tex_db, textures_out, config, "");
    auto replacements_path = file_util::get_jak_project_dir() / "custom_assets" /
                             game_version_names[config.game_version] / "texture_replacements";
    if (fs::exists(replacements_path)) {
      tex_db.replace_textures(replacements_path);
    }
    // LOCAL EXPERIMENT (Eco Island): a level's own texture swaps (custom_assets/jak1/levels/<level>/
    // texture_replacements/<tpage>/<texture>.png), applied only to this level's build: the game's own
    // levels and other custom levels keep the original textures.
    auto level_replacements =
        fs::path(file_util::get_file_path({input_file})).parent_path() / "texture_replacements";
    if (fs::exists(level_replacements)) {
      lg::info("custom level: using level texture replacements in {}", level_replacements.string());
      tex_db.replace_textures(level_replacements);
    }

    std::vector<std::string> processed_art_groups;

    // find all art groups used by the custom level in other dgos and extract sky and texture remap
    // if desired
    auto should_process_art_groups =
        (level_json.contains("art_groups") && !level_json.at("art_groups").empty()) ||
        (sky_name != "none" || texture_remap != "none");
    if (should_process_art_groups) {
      for (auto& dgo : config.dgo_names) {
        // remove "DGO/" prefix
        const auto& dgo_name = dgo.substr(4);
        ASSERT_MSG(
            db.obj_files_by_dgo.contains(dgo_name),
            fmt::format("{} DGO expected to be part of the ObjectDB but it is not!", dgo_name));
        const auto& files = db.obj_files_by_dgo.at(dgo_name);
        auto art_groups =
            find_art_groups(processed_art_groups,
                            level_json.value("art_groups", std::vector<std::string>{}), files);
        std::vector<level_tools::TextureRemap> tex_remap{};
        if (auto bsp = get_bsp_file(files, dgo_name)) {
          const auto& link_data = db.lookup_record(bsp.value()).linked_data;
          if (is_valid_bsp(link_data)) {
            level_tools::BspHeader level_file;
            level_file.read_from_file(link_data, dts, GameVersion::Jak1, true);
            auto bsp_name = bsp.value().name.substr(0, bsp.value().name.size() - 4);
            tex_remap = level_file.texture_remap_table;
            auto is_sky_bsp = bsp_name == sky_name;
            auto is_tex_remap_bsp = bsp_name == texture_remap;
            auto sky_and_tex_remap_same = sky_name == texture_remap;
            if (is_tex_remap_bsp) {
              lg::info("custom level: copying texture remap data from {}", texture_remap);
              // copy texture remap data from bsp
              file.texture_remap_table.resize(tex_remap.size());
              memcpy(file.texture_remap_table.data(), level_file.texture_remap_table.data(),
                     tex_remap.size() * sizeof(level_tools::TextureRemap));
              if (!tpages.empty()) {
                file.texture_ids.resize(tpages.size());
                for (size_t i = 0; i < tpages.size(); ++i) {
                  file.texture_ids[i] = tpages[i] << 20;
                }
              }
            }
            if (is_sky_bsp) {
              // copy adgif data from bsp
              lg::info("custom level: copying adgifs from {}", sky_name);
              auto& adgifs = file.adgifs.adgifs;
              adgifs.resize(level_file.adgifs.adgifs.size());
              memcpy(adgifs.data(), level_file.adgifs.adgifs.data(),
                     level_file.adgifs.adgifs.size() * sizeof(AdGifData));
            }
            if (sky_and_tex_remap_same && is_sky_bsp && is_tex_remap_bsp && tpages.empty()) {
              // if tpages json is empty and sky and tex remap are the same level, auto fill
              file.texture_ids.resize(level_file.texture_page_count);
              memcpy(file.texture_ids.data(), level_file.texture_ids.data(),
                     sizeof(u32) * level_file.texture_page_count);
              std::vector<u32> tex_ids;
              tex_ids.reserve(level_file.texture_page_count);
              for (auto& id : level_file.texture_ids) {
                tex_ids.push_back(id >> 20);
              }
              lg::info("custom level: login tpages automatically set to [{}]",
                       fmt::join(tex_ids, ", "));
            }
          }
        }
        for (const auto& ag : art_groups) {
          if (ag.name.length() > 3 && !ag.name.compare(ag.name.length() - 3, 3, "-ag")) {
            const auto& ag_file = db.lookup_record(ag);
            lg::info("custom level: extracting art group {}", ag_file.name_in_dgo);
            decompiler::MercSwapInfo info;
            decompiler::extract_merc(ag_file, tex_db, db.dts, tex_remap, pc_level, false,
                                     db.version(), info);
          }
        }
      }
    }

    // LOCAL EXPERIMENT (Eco Island): "merc_renames" {old mesh name: new name} renames extracted creature
    // meshes in this level's data, to match a renamed copy of the art group in the level's DGO
    // (tools/levelgen/dragon_rename_art.py). The PC renderer finds meshes by name and keeps other levels'
    // data cached, so a recoloured copy of e.g. Sandover's yakow must not share its mesh name.
    if (level_json.contains("merc_renames")) {
      auto renames = level_json.at("merc_renames").get<std::map<std::string, std::string>>();
      for (auto& model : pc_level.merc_data.models) {
        auto it = renames.find(model.name);
        if (it != renames.end()) {
          lg::info("custom level: renaming mesh {} to {}", model.name, it->second);
          model.name = it->second;
        }
      }
    }

    // LOCAL EXPERIMENT (Eco Island): "merc_copies" [{"from": mesh, "to": new name, "textures": dir,
    // "eye": png}] adds a second copy of an extracted creature mesh under a new name (for a renamed copy
    // of its art group, dragon_rename_art.py), drawn with its own textures: <level dir>/<dir>/<texture
    // name>.png where present (same size as the original), the rest shared. "eye": a fixed eye picture
    // for both eyes instead of the eye renderer's (a statue: no blinking). The original keeps its own
    // look, so e.g. the lurker flut-flut statue and the rideable flut-flut can share a level.
    if (level_json.contains("merc_copies")) {
      auto level_dir = fs::path(file_util::get_file_path({input_file})).parent_path();
      u32 next_combo = 0x7ff00000;  // ids no game texture uses (not loaded to the pool)
      for (auto& cp : level_json.at("merc_copies")) {
        auto from = cp.at("from").get<std::string>();
        auto to = cp.at("to").get<std::string>();
        auto tex_dir = level_dir / cp.value("textures", std::string("none"));
        auto eye_png = cp.contains("eye") ? level_dir / cp.at("eye").get<std::string>() : fs::path();
        std::map<std::string, s32> made;  // png path -> level texture index
        auto load_png = [&](const fs::path& p, const std::string& name, s32 w_want,
                            s32 h_want) -> s32 {
          auto key = p.string();
          if (made.count(key)) {
            return made.at(key);
          }
          int w, h;
          auto px = stbi_load(key.c_str(), &w, &h, 0, 4);
          if (!px) {
            lg::warn("custom level: merc copy {}: can't read {}", to, key);
            return -1;
          }
          if (w_want > 0 && (w != w_want || h != h_want)) {
            lg::warn("custom level: merc copy {}: {} is {}x{}, wanted {}x{}", to, key, w, h, w_want,
                     h_want);
            stbi_image_free(px);
            return -1;
          }
          auto& t = pc_level.textures.emplace_back();
          t.w = w;
          t.h = h;
          t.combo_id = next_combo++;
          t.debug_name = name;
          t.debug_tpage_name = "merc-copy";
          t.data.resize(w * h);
          memcpy(t.data.data(), px, w * h * 4);
          stbi_image_free(px);
          s32 idx = pc_level.textures.size() - 1;
          made[key] = idx;
          lg::info("custom level: merc copy {}: texture {} from {}", to, name, key);
          return idx;
        };
        auto fix_draw = [&](tfrag3::MercDraw& d) {
          if (d.eye_id != 0xff) {
            if (!eye_png.empty()) {
              s32 idx = load_png(eye_png, to + "-eye", 0, 0);
              if (idx >= 0) {
                d.tree_tex_id = idx;
                d.eye_id = 0xff;
              }
            }
            return;
          }
          if (d.tree_tex_id < 0 || d.tree_tex_id >= (s32)pc_level.textures.size()) {
            return;
          }
          auto orig = pc_level.textures.at(d.tree_tex_id);  // (copy: the vector may grow)
          auto p = tex_dir / (orig.debug_name + ".png");
          if (fs::exists(p)) {
            s32 idx = load_png(p, to + "-" + orig.debug_name, orig.w, orig.h);
            if (idx >= 0) {
              d.tree_tex_id = idx;
            }
          } else {
            lg::info("custom level: merc copy {}: keeps {} ({}, {}x{})", to, orig.debug_name,
                     orig.debug_tpage_name, orig.w, orig.h);
          }
        };
        bool found = false;
        for (size_t mi = 0; mi < pc_level.merc_data.models.size() && !found; mi++) {
          if (pc_level.merc_data.models[mi].name != from) {
            continue;
          }
          found = true;
          auto copy = pc_level.merc_data.models[mi];
          copy.name = to;
          // "envmap_grey": the chrome reflection map (blue-tinted on the flut's helmet and shin
          // guards) turned grey and scaled by this, so the copy's metal reads dark, not blue.
          float env_grey = cp.value("envmap_grey", -1.f);
          std::map<u32, s32> grey_env;  // original envmap index -> grey copy
          for (auto& e : copy.effects) {
            if (e.has_envmap && e.envmap_texture < pc_level.textures.size()) {
              auto orig = pc_level.textures.at(e.envmap_texture);
              lg::info("custom level: merc copy {}: envmap {} ({}, {}x{})", to, orig.debug_name,
                       orig.debug_tpage_name, orig.w, orig.h);
              if (env_grey >= 0.f) {
                if (!grey_env.count(e.envmap_texture)) {
                  auto& t = pc_level.textures.emplace_back(orig);
                  t.combo_id = next_combo++;
                  t.debug_name = to + "-env-" + orig.debug_name;
                  t.debug_tpage_name = "merc-copy";
                  for (auto& px : t.data) {
                    u32 r = px & 0xff, g = (px >> 8) & 0xff, b = (px >> 16) & 0xff;
                    u32 y = std::min(255.f, env_grey * (0.299f * r + 0.587f * g + 0.114f * b));
                    px = (px & 0xff000000) | (y << 16) | (y << 8) | y;
                  }
                  grey_env[e.envmap_texture] = pc_level.textures.size() - 1;
                }
                e.envmap_texture = grey_env.at(e.envmap_texture);
              }
            }
            for (auto& d : e.all_draws) {
              fix_draw(d);
            }
            for (auto& d : e.mod.fix_draw) {
              fix_draw(d);
            }
            for (auto& d : e.mod.mod_draw) {
              fix_draw(d);
            }
          }
          // "vertex_recolour": the shader multiplies each texture by a per-vertex colour, and the
          // flut's helmet/feather vertices are blue over pale textures. The copy gets its own vertices
          // (the original's stay as they are): blue -> near black, yellow/orange -> green, times the
          // same factors as the texture recolour (dragon_lurkflut_tex.py).
          // ("vertex_recolour": "white" instead: blue vertices -> neutral white at their brightness, the
          // rest kept: Deep Space's eco platforms, their lightning symbol white, the author 2026-12-31)
          bool recol_white = cp.contains("vertex_recolour") && cp.at("vertex_recolour").is_string() &&
                             cp.at("vertex_recolour").get<std::string>() == "white";
          bool recol_on = recol_white || (cp.contains("vertex_recolour") &&
                                          cp.at("vertex_recolour").is_boolean() &&
                                          cp.at("vertex_recolour").get<bool>());
          if (recol_on) {
            auto recol = [recol_white](u8* c) {
              float r = c[0], g = c[1], b = c[2];
              float mx = std::max({r, g, b}), mn = std::min({r, g, b});
              if (mx <= 0.f || (mx - mn) / mx < 0.2f) {
                return;
              }
              float h;  // degrees
              if (mx == r) {
                h = 60.f * std::fmod((g - b) / (mx - mn), 6.f);
              } else if (mx == g) {
                h = 60.f * ((b - r) / (mx - mn) + 2.f);
              } else {
                h = 60.f * ((r - g) / (mx - mn) + 4.f);
              }
              if (h < 0) {
                h += 360.f;
              }
              if (recol_white) {
                if (h >= 170.f && h <= 280.f) {
                  // (x1.6: the unlit symbol's dark blue reads as a dim white, not dark grey)
                  c[0] = c[1] = c[2] = (u8)std::min(255.f, mx * 1.6f);
                }
                return;
              }
              if (h >= 170.f && h <= 280.f) {  // blue: dark neutral grey
                u8 v = (u8)(mx * 0.35f);
                c[0] = c[1] = c[2] = v;
              } else if (h >= 12.f && h <= 62.f) {  // yellow/orange: green
                c[0] = (u8)(mx * 0.25f);
                c[1] = (u8)(mx * 0.62f);
                c[2] = (u8)(mx * 0.2f);
              }
            };
            std::map<u32, u32> new_vtx;  // shared vertex -> the copy's own
            auto& md = pc_level.merc_data;
            auto own = [&](tfrag3::MercDraw& d) {
              u32 first = md.indices.size();
              for (u32 i = 0; i < d.index_count; i++) {
                u32 vi = md.indices.at(d.first_index + i);
                if (vi != UINT32_MAX && vi < md.vertices.size()) {
                  if (!new_vtx.count(vi)) {
                    auto v = md.vertices[vi];
                    recol(v.rgba);
                    md.vertices.push_back(v);
                    new_vtx[vi] = md.vertices.size() - 1;
                  }
                  vi = new_vtx.at(vi);
                }
                md.indices.push_back(vi);
              }
              d.first_index = first;
            };
            for (auto& e : copy.effects) {
              for (auto& d : e.all_draws) {
                own(d);
              }
              for (auto& d : e.mod.fix_draw) {
                own(d);
              }
              for (auto& v : e.mod.vertices) {
                recol(v.rgba);
              }
            }
            lg::info("custom level: merc copy {}: {} own recoloured vertices", to, new_vtx.size());
          }
          lg::info("custom level: copied mesh {} as {}", from, to);
          pc_level.merc_data.models.push_back(std::move(copy));
        }
        if (!found) {
          lg::warn("custom level: merc copy: no mesh {} in this level", from);
        }
      }
    }

    // add textures
    if (level_json.contains("textures") && !level_json.at("textures").empty()) {
      std::map<std::string, std::vector<std::string>> processed_textures;
      auto tex_json = level_json.value("textures", std::vector<std::vector<std::string>>{});
      std::map<std::string, std::vector<std::string>> wanted_texs;
      for (auto& arr : tex_json) {
        auto tpage_name = arr[0];
        // we only want a select few textures
        if (arr.size() > 1) {
          for (size_t i = 1; i < arr.size(); i++) {
            wanted_texs.insert({tpage_name, {arr.begin() + 1, arr.end()}});
          }
        } else {
          // we want all textures from this tpage
          auto it = std::find_if(tex_db.tpage_names.begin(), tex_db.tpage_names.end(),
                                 [tpage_name](const std::pair<u32, std::string>& t) {
                                   return t.second == tpage_name;
                                 });
          if (it != tex_db.tpage_names.end()) {
            lg::info("custom level: adding all textures from tpage {}:", tpage_name);
            std::vector<std::string> tex_names;
            for (auto& [id, tex] : tex_db.textures) {
              if (tex_db.tpage_names.at(tex.page) == tpage_name) {
                lg::info("custom level: adding texture {} (tpage {})", tex.name, tex.page);
                tex_names.push_back(tex.name);
                pc_level.textures.push_back(make_texture(id, tex_db, true));
                processed_textures[tpage_name].push_back(tex.name);
              }
            }
            wanted_texs.insert({tpage_name, tex_names});
          }
        }
      }

      // first check the texture is not already in the level
      for (auto& level_tex : pc_level.textures) {
        auto tpage = level_tex.debug_tpage_name;
        auto name = level_tex.debug_name;
        auto it = std::find_if(
            wanted_texs.begin(), wanted_texs.end(),
            [tpage, name](const std::pair<std::string, std::vector<std::string>>& elt) {
              return elt.first == tpage &&
                     std::find(elt.second.begin(), elt.second.end(), name) != elt.second.end();
            });
        if (it != wanted_texs.end()) {
          processed_textures[level_tex.debug_tpage_name].push_back(level_tex.debug_name);
        }
      }

      // then add
      for (auto& [id, tex] : tex_db.textures) {
        auto db_tpage_name = tex_db.tpage_names.at(tex.page);
        for (auto& [wanted_tpage_name, wanted_tex_list] : wanted_texs) {
          auto processed = processed_textures[db_tpage_name];
          if (std::find(processed.begin(), processed.end(), tex.name) != processed.end()) {
            // lg::info("custom level: ignoring duplicate texture {} from {}", tex.name, tex.page);
            continue;
          }
          for (auto& wanted_tex : wanted_tex_list)
            if (db_tpage_name == wanted_tpage_name && tex.name == wanted_tex) {
              lg::info("custom level: adding texture {} from tpage {} ({})", tex.name, tex.page,
                       db_tpage_name);
              pc_level.textures.push_back(make_texture(id, tex_db, true));
              processed_textures[db_tpage_name].push_back(tex.name);
            }
        }
      }
    }
  }

  // add custom models to fr3
  if (gen_fr3 && level_json.contains("custom_models") && !level_json.at("custom_models").empty()) {
    auto models = level_json.at("custom_models").get<std::vector<std::string>>();
    for (auto& name : models) {
      add_model_to_level(GameVersion::Jak1, name, pc_level);
    }
  }

  // LOCAL EXPERIMENT (Eco Island): "common_models": these merc models of the level are also saved
  // alone as out/<prefix>/fr3/<common_fr3>.fr3, which the renderer loads at start next to GAME.fr3
  // (Loader::load_common), so they draw in every level: the robot called with D-pad right in the
  // base game (the author 2026-12-30). Their textures go by index (not into the texture pool).
  if (gen_fr3 && level_json.contains("common_models") && !level_json.at("common_models").empty()) {
    tfrag3::Level common;
    common.level_name = level_json.value("common_fr3", std::string("ecoisland"));
    std::map<u32, u32> tex_map;
    auto tex = [&](u32 i) -> u32 {
      if (!tex_map.count(i)) {
        auto t = pc_level.textures.at(i);
        t.load_to_pool = false;
        common.textures.push_back(t);
        tex_map[i] = common.textures.size() - 1;
      }
      return tex_map.at(i);
    };
    auto& src = pc_level.merc_data;
    auto& dst = common.merc_data;
    for (auto& name : level_json.at("common_models").get<std::vector<std::string>>()) {
      auto it = std::ranges::find_if(src.models, [&](auto& m) { return m.name == name; });
      if (it == src.models.end()) {
        lg::warn("custom level: common model {} isn't in this level", name);
        continue;
      }
      auto copy = *it;
      std::map<u32, u32> vmap;
      bool ok = true;
      auto own = [&](tfrag3::MercDraw& d) {
        u32 first = dst.indices.size();
        for (u32 i = 0; i < d.index_count; i++) {
          u32 vi = src.indices.at(d.first_index + i);
          if (vi != UINT32_MAX) {
            if (!vmap.count(vi)) {
              dst.vertices.push_back(src.vertices.at(vi));
              vmap[vi] = dst.vertices.size() - 1;
            }
            vi = vmap.at(vi);
          }
          dst.indices.push_back(vi);
        }
        d.first_index = first;
        if (d.eye_id == 0xff && d.tree_tex_id >= 0 &&
            d.tree_tex_id < (s32)pc_level.textures.size()) {
          d.tree_tex_id = tex(d.tree_tex_id);
        }
      };
      for (auto& e : copy.effects) {
        if (e.has_mod_draw || !e.mod.mod_draw.empty()) {
          ok = false;
        }
        if (e.has_envmap && e.envmap_texture < pc_level.textures.size()) {
          e.envmap_texture = tex(e.envmap_texture);
        }
        for (auto& d : e.all_draws) {
          own(d);
        }
        for (auto& d : e.mod.fix_draw) {
          own(d);
        }
      }
      if (!ok) {
        lg::warn("custom level: common model {} has modifiable draws: skipped", name);
        continue;
      }
      lg::info("custom level: common model {} ({} vertices)", name, vmap.size());
      dst.models.push_back(std::move(copy));
    }
    // "common_textures": pictures told to the texture pool in every level (load_to_pool), e.g. the
    // robot scope's blue ring (the author 2027-01-02: "The robots blue scope doesnt appear in deep
    // space"): {"page": tpage id, "index": its entry, "png": path from this .jsonc, "name": ...}.
    // A level's own copy with the same id can come and go: the pool keeps every source.
    if (level_json.contains("common_textures")) {
      auto level_dir = fs::path(file_util::get_file_path({input_file})).parent_path();
      for (auto& ct : level_json.at("common_textures")) {
        auto png = (level_dir / ct.at("png").get<std::string>()).string();
        int w, h;
        auto px = stbi_load(png.c_str(), &w, &h, 0, 4);
        if (!px) {
          lg::warn("custom level: common texture: can't read {}", png);
          continue;
        }
        auto& t = common.textures.emplace_back();
        t.w = w;
        t.h = h;
        t.combo_id = (ct.at("page").get<u32>() << 16) | ct.at("index").get<u32>();
        t.debug_name = ct.value("name", std::string("common"));
        t.debug_tpage_name = ct.value("tpage_name", std::string("common"));
        t.load_to_pool = true;
        t.data.resize(w * h);
        memcpy(t.data.data(), px, w * h * 4);
        stbi_image_free(px);
        lg::info("custom level: common texture {} ({}x{}) from {}", t.debug_name, w, h, png);
      }
    }
    save_pc_data(common.level_name, common,
                 file_util::get_jak_project_dir() / "out" / output_prefix / "fr3");
  }

  // Save the GOAL level
  auto result = file.save_object_file();
  lg::print("Level bsp file size {} bytes\n", result.size());
  auto save_path = file_util::get_jak_project_dir() / bsp_output_file;
  file_util::create_dir_if_needed_for_file(save_path);
  lg::print("Saving to {}\n", save_path.string());
  file_util::write_binary_file(save_path, result.data(), result.size());

  // Save the PC level
  if (gen_fr3) {
    save_pc_data(file.name, pc_level,
                 file_util::get_jak_project_dir() / "out" / output_prefix / "fr3");
  }

  return true;
}
}  // namespace jak1
