#include <algorithm>

#include "common/log/log.h"
#include "common/util/Assert.h"
#include "common/util/FileUtil.h"
#include "common/util/json_util.h"
#include "common/util/read_iso_file.h"
#include "common/util/term_util.h"
#include "common/util/unicode_util.h"

#include "decompiler/config.h"
#include "decompiler/decompilation_process.h"
#include "decompiler/extractor/extractor_util.h"
#include "decompiler/extractor/recipe.h"
#include "goalc/compiler/Compiler.h"

#include "third-party/CLI11.hpp"

// used for - decompiler_out/<jak1> and iso_data/<jak1>
const std::unordered_map<std::string, std::string> data_subfolders = {{"jak1", "jak1"},
                                                                      {"jak2", "jak2"},
                                                                      {"jak3", "jak3"}};

IsoFile extract_files(fs::path input_file_path, fs::path extracted_iso_path) {
  lg::info(
      "Note: Provided game data path '{}' points to a file, not a directory. Assuming it's an ISO "
      "file and attempting to extract!",
      input_file_path.string());

  fs::create_directories(extracted_iso_path);

  auto fp = file_util::open_file(input_file_path, "rb");
  ASSERT_MSG(fp, "failed to open input ISO file");
  IsoFile iso = unpack_iso_files(fp, extracted_iso_path, true, true);
  fclose(fp);
  return iso;
}

std::tuple<std::optional<ISOMetadata>, ExtractorErrorCode> validate(
    const std::string& game_name,
    const fs::path& extracted_iso_path,
    const uint64_t expected_hash,
    const int expected_num_files) {
  if (!fs::exists(extracted_iso_path / "DGO")) {
    lg::error("input folder doesn't have a DGO folder. Is this the right input?");
    return {std::nullopt, ExtractorErrorCode::VALIDATION_BAD_EXTRACTION};
  }

  const auto [serial, elf_hash] = findElfFile(extracted_iso_path);

  if (!serial || !elf_hash) {
    lg::error("Unable to locate a Serial/ELF file!");
    // No point in continuing here
    return {std::nullopt, ExtractorErrorCode::VALIDATION_CANT_LOCATE_ELF};
  }

  // Find the game in our tracking database
  const auto& iso_database = extractor_iso_database();
  auto dbEntry = iso_database.find(serial.value());
  if (dbEntry == iso_database.end()) {
    lg::error("Serial '{}' not found in the validation database", serial.value());
    log_potential_new_db_entry(ExtractorErrorCode::VALIDATION_SERIAL_MISSING_FROM_DB,
                               serial.value(), elf_hash.value(), expected_num_files, expected_hash);
    return {std::nullopt, ExtractorErrorCode::VALIDATION_SERIAL_MISSING_FROM_DB};
  }

  auto& metaMap = dbEntry->second;
  auto meta_entry = metaMap.find(elf_hash.value());
  if (meta_entry == metaMap.end()) {
    lg::error(
        "ELF Hash '{}' not found in the validation database, is this a new or "
        "modified version of the same game?",
        elf_hash.value());
    log_potential_new_db_entry(ExtractorErrorCode::VALIDATION_ELF_MISSING_FROM_DB, serial.value(),
                               elf_hash.value(), expected_num_files, expected_hash);
    return {std::nullopt, ExtractorErrorCode::VALIDATION_ELF_MISSING_FROM_DB};
  }

  auto& version_info = meta_entry->second;
  // Print out some information
  lg::info("Detected Game Metadata:");
  lg::info("\tDetected - {}", version_info.canonical_name);
  lg::info("\tRegion - {}", get_territory_name(version_info.region));
  lg::info("\tSerial - {}", dbEntry->first);
  lg::info("\tUses Decompiler Config Version - {}", version_info.decomp_config_version);

  // Make sure the game provided matches the expected game (game arg must be provided for jak 2/3)
  if (version_info.game_name != game_name) {
    lg::error("Serial '{}' is for {}, expecting an ISO for {}", serial.value(),
              version_info.game_name, game_name);
    return {std::nullopt, ExtractorErrorCode::VALIDATION_SERIAL_MISSING_FROM_DB};
  }

  // - Number of Files
  if (version_info.num_files != expected_num_files) {
    lg::error("Extracted an unexpected number of files. Expected '{}', Actual '{}'",
              version_info.num_files, expected_num_files);
    return {std::nullopt, ExtractorErrorCode::VALIDATION_INCORRECT_EXTRACTION_COUNT};
  }
  // Check the ISO Hash
  if (version_info.contents_hash.count(expected_hash) == 0) {
    std::string all_expected;
    for (const auto& hash : version_info.contents_hash) {
      all_expected += fmt::format("{}, ", hash);
    }
    lg::error("Overall ISO content's hash does not match. Expected '{}', Actual '{}'", all_expected,
              expected_hash);
    return {std::make_optional(version_info),
            ExtractorErrorCode::VALIDATION_FILE_CONTENTS_UNEXPECTED};
  }

  return {
      std::make_optional(version_info),
      ExtractorErrorCode::SUCCESS,
  };
}

ExtractorErrorCode decompile(const fs::path& in_folder,
                             const std::string& data_subfolder,
                             const std::string& config_override) {
  // Determine which config to use from the database
  const auto version_info = get_version_info_or_default(in_folder);

  // Mod Source (local, AI-assisted): a mod's recipe-passes.jsonc can set options of the normal decompile in
  // "base_config" (e.g. rip_levels: the level models most recipes are made on), merged over the user's override
  auto passes_file =
      file_util::get_jak_project_dir() / "custom_assets" / data_subfolder / "recipe-passes.jsonc";
  std::string base_override = config_override;
  if (fs::exists(passes_file)) {
    auto passes = parse_commented_json(file_util::read_text_file(passes_file), passes_file.string());
    if (passes.contains("base_config")) {
      auto over = parse_commented_json(config_override.empty() ? "{}" : config_override, "override");
      over.update(passes.at("base_config"));
      base_override = over.dump();
      lg::info("mod decompile options: {}", base_override);
    }
  }

  decompiler::Config config = decompiler::read_config_file(
      file_util::get_jak_project_dir() / "decompiler" / "config" / version_info.game_name /
          fmt::format("{}_config.jsonc", version_info.game_name),
      version_info.decomp_config_version, base_override);

  auto out_folder = file_util::get_jak_project_dir() / "decompiler_out" / data_subfolder;

  // Mod Source (local, 2026-12-30, AI-assisted): "iso:" recipes (music banks) read the player's ISO files. The
  // launcher keeps those outside the mod folder (active/<game>/data/iso_data/<game>), so point at the input folder
  // as the compile step does, or they fail here with a red error and only get rebuilt by the compile step.
  file_util::set_iso_data_dir(absolute(in_folder));

  const auto result = run_decompilation_process(config, in_folder, out_folder, true);
  if (result != 0) {
    return ExtractorErrorCode::DECOMPILATION_GENERIC_ERROR;
  }

  // Mod Source (local, AI-assisted): the extra rips the mod's recipes were made on (custom_assets/<game>/
  // recipe-passes.jsonc), e.g. cutscene animations on the models they move. Each pass decompiles again with its
  // own config and decompiler switches, its glbs go to decompiler_out/<game>/recipe-src/<name>/<level>/ and
  // everything else to a work folder that is removed after.
  if (fs::exists(passes_file)) {
    auto passes = parse_commented_json(file_util::read_text_file(passes_file), passes_file.string());
    for (const auto& pass : passes.at("passes")) {
      if (pass.value("after_recipes", false)) {
        continue;  // run below, once the recipes are rebuilt
      }
      const std::string name = pass.at("name").get<std::string>();
      const std::string src_rel = fmt::format("decompiler_out/{}/recipe-src/{}", data_subfolder, name);
      const std::string work_rel = fmt::format("decompiler_out/{}/recipe-src/_work", data_subfolder);
      auto over = parse_commented_json(config_override.empty() ? "{}" : config_override, "override");
      if (pass.contains("config")) {
        over.update(pass.at("config"));
      }
      over["rip_levels"] = true;
      over["rip_levels_dir"] = src_rel;
      over["fr3_out_dir"] = work_rel + "/fr3";
      auto pass_dir = file_util::get_jak_project_dir() / src_rel;
      if (fs::exists(pass_dir)) {
        fs::remove_all(pass_dir);
      }
      // an env value can name a folder of the pass as "$PASS_DIR/...", e.g. the face data dump; it is created
      std::vector<std::string> env_names;
      if (pass.contains("env")) {
        for (const auto& [k, v] : pass.at("env").items()) {
          std::string val = v.get<std::string>();
          const std::string ph = "$PASS_DIR";
          if (val.rfind(ph, 0) == 0) {
            val = (pass_dir / val.substr(std::min(val.size(), ph.size() + 1))).string();
            fs::create_directories(val);
          }
#ifdef _WIN32
          // wide: val is UTF-8 (fs::path::string), read back by get_env (_wgetenv)
          _wputenv_s(utf8_string_to_wide_string(k).c_str(), utf8_string_to_wide_string(val).c_str());
#else
          setenv(k.c_str(), val.c_str(), 1);
#endif
          env_names.push_back(k);
        }
      }
      lg::info("recipe pass {}: {}", name, over.dump());
      decompiler::Config pass_config = decompiler::read_config_file(
          file_util::get_jak_project_dir() / "decompiler" / "config" / version_info.game_name /
              fmt::format("{}_config.jsonc", version_info.game_name),
          version_info.decomp_config_version, over.dump());
      const auto work_dir = file_util::get_jak_project_dir() / work_rel;
      const auto pass_result = run_decompilation_process(pass_config, in_folder, work_dir, false);  // not minimal: the STRs too
      for (const auto& k : env_names) {
#ifdef _WIN32
        _wputenv_s(utf8_string_to_wide_string(k).c_str(), L"");
#else
        unsetenv(k.c_str());
#endif
      }
      fs::remove_all(work_dir);
      if (pass_result != 0) {
        lg::error("recipe pass {} failed", name);
        return ExtractorErrorCode::DECOMPILATION_GENERIC_ERROR;
      }
    }

    // Mod Source (local, AI-assisted): texture replacements that are recipes (e.g. the title logo) only exist once
    // the recipes are rebuilt from this decompile, after the levels using them were already written. Rebuild the
    // recipes now and run the "after_recipes" passes: a decompile of just those levels that writes their fr3
    // files again (to the normal out folder unless the pass says otherwise), now with the replaced textures.
    bool any_after = false;
    for (const auto& pass : passes.at("passes")) {
      any_after = any_after || pass.value("after_recipes", false);
    }
    if (any_after) {
      resolve_recipes(file_util::get_jak_project_dir() / "custom_assets" / data_subfolder, out_folder);
    }
    for (const auto& pass : passes.at("passes")) {
      if (!pass.value("after_recipes", false)) {
        continue;
      }
      const std::string name = pass.at("name").get<std::string>();
      const std::string work_rel = fmt::format("decompiler_out/{}/recipe-src/_work", data_subfolder);
      auto over = parse_commented_json(config_override.empty() ? "{}" : config_override, "override");
      if (pass.contains("config")) {
        over.update(pass.at("config"));
      }
      lg::info("after-recipes pass {}: {}", name, over.dump());
      decompiler::Config pass_config = decompiler::read_config_file(
          file_util::get_jak_project_dir() / "decompiler" / "config" / version_info.game_name /
              fmt::format("{}_config.jsonc", version_info.game_name),
          version_info.decomp_config_version, over.dump());
      const auto work_dir = file_util::get_jak_project_dir() / work_rel;
      const auto pass_result = run_decompilation_process(pass_config, in_folder, work_dir, true);
      fs::remove_all(work_dir);
      if (pass_result != 0) {
        lg::error("after-recipes pass {} failed", name);
        return ExtractorErrorCode::DECOMPILATION_GENERIC_ERROR;
      }
    }
  }
  return ExtractorErrorCode::SUCCESS;
}

// (local, 2027-01-01, AI-assisted) Mod Source: a mod's recipe-passes.jsonc can list the disc versions its models
// were made on ("discs": decompiler config versions, e.g. "ntsc_v2"). Check the player's disc against it as soon as
// it is known (right after the ISO is extracted, and again at the start of the decompile and compile steps), so a
// disc the models can't be rebuilt from stops the install at once instead of after the long decompile.
// Returns the disc's name for messages, or "" if the disc can't be told (no buildinfo.json / unknown ELF).
std::string detected_disc_name(const fs::path& iso_data_path, std::string* config_version) {
  const auto build_info = get_buildinfo_from_path(iso_data_path);
  if (!build_info) {
    return "";
  }
  const auto info = get_version_info_from_build_info(build_info.value());
  if (!info) {
    return "";
  }
  if (config_version) {
    *config_version = info->decomp_config_version;
  }
  const std::string& dv = info->decomp_config_version;
  const bool black = std::find(info->flags.begin(), info->flags.end(), "jak1-black-label") != info->flags.end();
  // (2027-01-01) named by game version, not label colour: a black label disc ripped by the author (mastered
  // 2001-11-27, before launch) is "ntsc_v2" too, which OpenGOAL's list calls red label.
  const std::string disc = black                ? "NTSC-U version 1"
                           : dv == "ntsc_v1"    ? "NTSC-U version 1 (Korean)"
                           : dv == "ntsc_v2"    ? "NTSC-U version 2"
                           : dv == "pal"        ? "PAL (Europe)"
                           : dv == "jp"         ? "Japanese"
                                                : dv;
  return fmt::format("{} ({}, {})", disc, build_info->serial, dv);
}

ExtractorErrorCode check_mod_disc(const fs::path& iso_data_path, const std::string& data_subfolder) {
  const auto passes_file =
      file_util::get_jak_project_dir() / "custom_assets" / data_subfolder / "recipe-passes.jsonc";
  if (!fs::exists(passes_file)) {
    return ExtractorErrorCode::SUCCESS;
  }
  const auto passes = parse_commented_json(file_util::read_text_file(passes_file), passes_file.string());
  if (!passes.contains("discs")) {
    return ExtractorErrorCode::SUCCESS;
  }
  std::string dv;
  const std::string name = detected_disc_name(iso_data_path, &dv);
  if (name.empty()) {
    lg::warn("Could not tell which disc version your game files are from (no buildinfo.json in {}), so the "
             "mod's disc check was skipped.",
             iso_data_path.string());
    return ExtractorErrorCode::SUCCESS;
  }
  std::string wanted;
  for (const auto& d : passes.at("discs")) {
    if (d.get<std::string>() == dv) {
      lg::info("Mod disc check: {} is supported", name);
      return ExtractorErrorCode::SUCCESS;
    }
    wanted += (wanted.empty() ? "" : ", ") + d.get<std::string>();
  }
  lg::error("Your game files are from the {} disc. This mod's models are rebuilt from your own game files and "
            "were made on NTSC-U version 2 game files (SCUS-97124, ntsc_v2; supported: {}), so they can't be "
            "built from this disc version. Stopping now, before the long decompile and compile steps. Install "
            "the mod from an NTSC-U version 2 disc image (the label colour doesn't tell: black label discs can "
            "be version 2).",
            name, wanted);
  return ExtractorErrorCode::MOD_UNSUPPORTED_DISC;
}

const std::unordered_map<std::string, GameIsoFlags> game_iso_flag_names = {
    {"jak1-black-label", FLAG_JAK1_BLACK_LABEL}};

ExtractorErrorCode compile(const fs::path& iso_data_path,
                           const std::string& data_subfolder,
                           emitter::InstructionSet instr_str) {
  // Determine which config to use from the database
  const auto version_info = get_version_info_or_default(iso_data_path);

  Compiler compiler(game_name_to_version(version_info.game_name), instr_str);
  compiler.make_system().set_constant("*iso-data*", absolute(iso_data_path).string());
  compiler.make_system().set_constant("*use-iso-data-path*", true);
  file_util::set_iso_data_dir(absolute(iso_data_path));
  lg::info("set iso_data_dir to {}", absolute(iso_data_path).string());

  int flags = 0;
  for (const auto& flag : version_info.flags) {
    if (auto it = game_iso_flag_names.find(flag); it != game_iso_flag_names.end()) {
      flags |= it->second;
    }
  }

  compiler.get_goos().set_global_variable_to_int("*default-territory*", version_info.region);
  if (version_info.game_name == "jak1") {
    compiler.make_system().set_constant("*jak1-full-game*", !(flags & FLAG_JAK1_BLACK_LABEL));
    compiler.get_goos().set_global_variable_to_symbol(
        "*jak1-full-game*", !(flags & FLAG_JAK1_BLACK_LABEL) ? "#t" : "#f");
  }

  auto project_path = file_util::get_jak_project_dir() / "goal_src" / data_subfolder / "game.gp";
  if (!fs::exists(project_path)) {
    return ExtractorErrorCode::COMPILATION_BAD_PROJECT_PATH;
  }

  // Mod Source: models cut from game art ship as recipes; rebuild them from this player's own
  // decompiled files before the levels that use them are built.
  // (local, 2026-12-30, AI-assisted) stop if any failed: a level built without them is missing most of its art
  // and crashes the game, so say what went wrong instead of building it
  const int recipe_failures =
      resolve_recipes(file_util::get_jak_project_dir() / "custom_assets" / data_subfolder,
                      file_util::get_jak_project_dir() / "decompiler_out" / data_subfolder);
  if (recipe_failures > 0) {
    lg::error(
        "{} of the mod's models could not be rebuilt from your game files (see the errors above), so the mod "
        "was not built. Your game files may be from a disc version the mod does not support yet, or the "
        "decompile step did not finish: run the decompile again, then this step.",
        recipe_failures);
    // (local, 2026-12-30, AI-assisted) name the disc, so a player's log says at once if that is the cause
    // (2027-01-01: only if it could be told; without buildinfo.json the old default claimed black label)
    const std::string disc = detected_disc_name(iso_data_path, nullptr);
    if (disc.empty()) {
      lg::error("Could not tell which disc version your game files are from (no buildinfo.json in {}).",
                iso_data_path.string());
    } else {
      lg::error("Your game files are from the {} disc. The mod's models were made on NTSC-U version 2 game "
                "files (SCUS-97124, ntsc_v2).",
                disc);
    }
    return ExtractorErrorCode::COMPILATION_RECIPES_FAILED;
  }

  compiler.make_system().load_project_file(project_path.string());
  compiler.run_front_end_on_string("(mi)");

  return ExtractorErrorCode::SUCCESS;
}

void launch_game(const std::string& game_version) {
  system(fmt::format("\"{}\" -g {}", (file_util::get_jak_project_dir() / "../gk").string(),
                     game_version)
             .c_str());
}

int main(int argc, char** argv) {
  ArgumentGuard u8_guard(argc, argv);

  fs::path input_file_path;
  fs::path project_path_override;
  fs::path extraction_path;
  bool flag_runall = false;
  bool flag_extract = false;
  bool flag_fail_on_validation = false;
  bool flag_decompile = false;
  bool flag_compile = false;
  bool flag_play = false;
  bool flag_folder = false;
  std::string game_name = "jak1";
  std::string decomp_config_override = "{}";
#if defined(__aarch64__) || defined(_M_ARM64)
  std::string instr_set_name = "arm64";
#else
  std::string instr_set_name = "x86";
#endif

  lg::initialize();

  CLI::App app{"OpenGOAL Extractor (ISO Tools + Decompiler + Compiler)"};
  app.add_option("game-files-path", input_file_path,
                 "The path to the folder with the ISO extracted or the ISO itself")
      ->required();
  app.add_option("--proj-path", project_path_override,
                 "Explicitly set the location of the 'data/' folder");
  app.add_option("--extract-path", extraction_path,
                 "Explicitly set the location for where the ISO should be extracted");
  app.add_option("-g,--game", game_name, "Specify the game name, defaults to 'jak1'");
  app.add_option(
      "--decomp-config-override", decomp_config_override,
      "JSON provided will be merged with the decompiler config, use to override options");
  app.add_flag("-a,--all", flag_runall, "Run all steps, from extraction to playing the game");
  app.add_flag("-e,--extract", flag_extract, "Extract the ISO");
  app.add_flag("-v,--validate", flag_fail_on_validation,
               "Fail on validation errors during extraction");
  app.add_flag("-d,--decompile", flag_decompile, "Decompile the game data");
  app.add_flag("-c,--compile", flag_compile, "Compile the game");
  app.add_flag("-p,--play", flag_play, "Play the game");
  std::string recipe_in, recipe_out, recipe_root;
  app.add_option("--recipe", recipe_in, "Rebuild one Mod Source recipe (with --recipe-out), then exit");
  app.add_option("--recipe-out", recipe_out, "Output glb for --recipe");
  app.add_option("--recipe-root", recipe_root, "Decompiler output folder for --recipe");
  std::string recipe_all;
  app.add_option("--recipe-all", recipe_all,
                 "Rebuild every Mod Source recipe under a folder (even up to date ones), then exit");
  app.add_flag("-f,--folder", flag_folder, "Take ISO input from a folder");
  app.add_option("--instruction-set", instr_set_name,
                 "Select the x86 or ARM64 code generation backend.");
  define_common_cli_arguments(app);
  app.validate_positionals();
  CLI11_PARSE(app, argc, argv);

  emitter::InstructionSet instr_set;
  if (instr_set_name == "x86") {
    instr_set = emitter::InstructionSet::X86;
  } else if (instr_set_name == "arm64") {
    instr_set = emitter::InstructionSet::ARM64;
  } else {
    lg::error("Instruction set '{}' must be 'x86' or 'arm64'", instr_set_name);
    return 1;
  }

  lg::info("Working Directory - {}", fs::current_path().string());


  // If no flag is set, we default to running everything
  if (!flag_extract && !flag_decompile && !flag_compile && !flag_play) {
    lg::info("Running all steps, no flags provided!");
    flag_runall = true;
  }
  if (flag_runall) {
    flag_extract = true;
    flag_decompile = true;
    flag_compile = true;
    flag_play = true;
  }

  // - SETUP
  if (!project_path_override.empty()) {
    if (!fs::exists(project_path_override)) {
      lg::error("Error: project path override '{}' does not exist", project_path_override.string());
      return static_cast<int>(ExtractorErrorCode::INVALID_CLI_INPUT_MISSING_FOLDER);
    }
    auto ok = file_util::setup_project_path(project_path_override);
    if (!ok) {
      lg::error("Could not setup project path!");
      return 1;
    }
  } else {
    auto ok = file_util::setup_project_path({});
    if (!ok) {
      lg::error("Could not setup project path!");
      return 1;
    }
  }

  if (!recipe_all.empty()) {
    return resolve_recipes(recipe_all,
                           !recipe_root.empty() ? fs::path(recipe_root)
                                                : file_util::get_jak_project_dir() / "decompiler_out" / "jak1",
                           true) == 0
               ? 0
               : 1;
  }

  if (!recipe_in.empty()) {
    try {
      resolve_recipe(recipe_in, recipe_out.empty() ? recipe_in.substr(0, recipe_in.size() - 4) : recipe_out,
                     !recipe_root.empty()
                         ? fs::path(recipe_root)
                         : file_util::get_jak_project_dir() / "decompiler_out" / "jak1");
    } catch (std::exception& e) {
      lg::error("recipe: {}", e.what());
      return 1;
    }
    return 0;
  }

  try {
    lg::set_file("extractor");
    if (_cli_flag_disable_ansi) {
      lg::disable_ansi_colors();
    }
  } catch (const std::exception& e) {
    lg::error("Failed to setup logging: {}", e.what());
    return 1;
  }

  fs::path iso_data_path;

  // - INPUT VALIDATION
  if (!fs::exists(input_file_path)) {
    lg::error("Error: input game file path '{}' does not exist", input_file_path.string());
    return static_cast<int>(ExtractorErrorCode::INVALID_CLI_INPUT_MISSING_FOLDER);
  }
  if (data_subfolders.count(game_name) == 0) {
    lg::error("Error: input game name '{}' is not valid", game_name);
    return static_cast<int>(ExtractorErrorCode::INVALID_CLI_INPUT);
  }
  std::string data_subfolder = data_subfolders.at(game_name);

  if (flag_extract) {
    // we extract to a temporary location because we don't know what we're extracting yet!
    fs::path temp_iso_extract_location = file_util::get_jak_project_dir() / "iso_data" / "_temp";
    if (!extraction_path.empty()) {
      temp_iso_extract_location = extraction_path / "_temp";
    }
    lg::info("Extracting ISO to temporary dir at: {}", temp_iso_extract_location.string());
    if (input_file_path != temp_iso_extract_location) {
      // in case input is also output, don't just wipe everything (weird)
      fs::remove_all(temp_iso_extract_location);
    }
    fs::create_directories(temp_iso_extract_location);

    if (fs::is_regular_file(input_file_path)) {
      // If it's a file, then it better be an iso file
      const auto [iso_ok, iso_code] = is_iso_file(input_file_path);
      if (!iso_ok) {
        return static_cast<int>(iso_code);
      }

      // Extract to the temporary location
      const auto iso_file = extract_files(input_file_path, temp_iso_extract_location);
      // Get hash and file count
      const auto [hash, file_count] = calculate_extraction_hash(iso_file);
      // Validate the result to determine the release
      const auto [version_info, validate_code] =
          validate(game_name, temp_iso_extract_location, hash, file_count);
      if (validate_code == ExtractorErrorCode::VALIDATION_BAD_EXTRACTION ||
          (flag_fail_on_validation && validate_code != ExtractorErrorCode::SUCCESS)) {
        return static_cast<int>(validate_code);
      }
      // Finalize the folder name now that we know where it should go
      if (!version_info) {
        lg::error("could not verify release, so not finalizing iso_data, leaving in '_temp'");
        iso_data_path = temp_iso_extract_location;
      } else {
        // We know the version since we just extracted it, so the user didn't need to provide this
        // explicitly
        data_subfolder = data_subfolders.at(version_info->game_name);
        game_name = version_info->game_name;
        if (!extraction_path.empty()) {
          iso_data_path = extraction_path / data_subfolder;
        } else {
          iso_data_path = file_util::get_jak_project_dir() / "iso_data" / data_subfolder;
        }
        if (fs::exists(iso_data_path) && iso_data_path != temp_iso_extract_location) {
          fs::remove_all(iso_data_path);
        }

        // std::filesystem doesn't have a rename for dirs...
        // NOTE - potential disaster here, don't do either if the directories are the same location
        // or don't copy if the temp location is _inside_ the destination directory
        if (!file_util::is_dir_in_dir(iso_data_path, temp_iso_extract_location)) {
          fs::copy(temp_iso_extract_location, iso_data_path, fs::copy_options::recursive);
        }
        if (iso_data_path != temp_iso_extract_location) {
          // in case input is also output, don't just wipe everything (weird)
          fs::remove_all(temp_iso_extract_location);
        }
      }
    } else if (fs::is_directory(input_file_path)) {
      if (!flag_folder) {
        // if we didn't request a folder explicitly, but we got one, assume something went wrong.
        lg::error("got a folder, but didn't provide the folder flag");
        return static_cast<int>(ExtractorErrorCode::INVALID_CLI_INPUT);
      }
      iso_data_path = input_file_path;
      // Get hash and file count
      const auto [hash, file_count] = calculate_extraction_hash(iso_data_path);
      // Validate
      auto [version_info, validate_code] = validate(game_name, iso_data_path, hash, file_count);
      if (validate_code == ExtractorErrorCode::VALIDATION_BAD_EXTRACTION ||
          (flag_fail_on_validation && validate_code != ExtractorErrorCode::SUCCESS)) {
        return static_cast<int>(validate_code);
      }
      if (version_info) {
        data_subfolder = data_subfolders.at(version_info->game_name);
        game_name = version_info->game_name;
      }
    }

    // write out a json file with some metadata for the game
    if (fs::exists(iso_data_path / "buildinfo.json")) {
      fs::remove(iso_data_path / "buildinfo.json");
    }
    const auto [serial, elf_hash] = findElfFile(iso_data_path);
    BuildInfo build_info;
    if (serial.has_value()) {
      build_info.serial = serial.value();
    }
    if (elf_hash.has_value()) {
      build_info.elf_hash = elf_hash.value();
    }
    const nlohmann::json json_data{build_info};
    file_util::write_text_file((iso_data_path / "buildinfo.json").string(), json_data.dump(2));
  } else {
    // If we did not extract, we have no clue what game the user is trying to decompile / compile
    // this is why the user has to specify this!
    if (flag_folder) {
      iso_data_path = input_file_path;
    } else {
      iso_data_path = file_util::get_jak_project_dir() / "iso_data" / data_subfolder;
    }
  }

  // (local, 2027-01-01, AI-assisted) Mod Source: stop at once on a disc the mod's models can't be built from
  if (flag_extract || flag_decompile || flag_compile) {
    const auto disc_code = check_mod_disc(iso_data_path, data_subfolder);
    if (disc_code != ExtractorErrorCode::SUCCESS) {
      return static_cast<int>(disc_code);
    }
  }

  if (flag_decompile) {
    try {
      const auto status_code = decompile(iso_data_path, data_subfolder, decomp_config_override);
      if (status_code != ExtractorErrorCode::SUCCESS) {
        return static_cast<int>(status_code);
      }
    } catch (std::exception& e) {
      lg::error("Error during decompile: {}", e.what());
      return static_cast<int>(ExtractorErrorCode::DECOMPILATION_GENERIC_ERROR);
    }
  }

  if (flag_compile) {
    const auto status_code = compile(iso_data_path, data_subfolder, instr_set);
    if (status_code != ExtractorErrorCode::SUCCESS) {
      return static_cast<int>(status_code);
    }
  }

  if (flag_play) {
    launch_game(game_name);
  }

  return 0;
}
