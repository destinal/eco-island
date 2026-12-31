;; DGO for the "dragon" level (local experiment; renamed from pufarena / PFA.DGO 2026-12-10).
;; Order: level code, tpages (village1's, as test-zone, since we use village1 sky/tex_remap),
;; art groups, level data. The puffer art group is extracted from the player's own game
;; copy at build time (art_groups in dragon.jsonc) - nothing of Sony's is shipped.
("DRG.DGO"
 (;; the final boss's yellow "BFG" shot particles, unmodified game code (also in FIN.DGO)
  "robotboss-part.o"
  ;; the zoomer (2026-12-11): the game's racer, code as in FIC.DGO (Fire Canyon); "Zoomer Mk2" (2026-12-17): on Eco Island
  ;; only, 8% faster and its engine 15% quieter (target-racer.gc zoomer-mk2?; the base game's zoomer is unchanged)
  "target-racer-h.o"
  "racer-part.o"
  "racer.o"
  "target-racer.o"
  "racer-states.o"
  "collide-reaction-racer.o"
  ;; the ships' cannons (2026-12-12): Misty's cannon and its cannonball, unmodified game code (BEA/MIS)
  "mistycannon.o"
  ;; the ring race (2026-12-12): Precursor Basin's race rings, unmodified game code (ROL.DGO)
  "rolling-race-ring.o"
  ;; the Dark Eco Hydra's neck (2026-12-15): Sentinel Beach's twister, unmodified game code (BEA.DGO)
  "twister.o"
  ;; the giant tree's foot (2026-12-15): Misty's rock see-saw and Spider Cave's web, unmodified game code
  "misty-teetertotter.o"
  "spiderwebs.o"
  ;; the glacier trooper, his machine and the two drillers (2026-12-20): Snowy Mountain's and Spider Cave's, unmodified
  "snow-ram-h.o" "snow-ram-boss.o" "snow-ram.o" "cavecrystal-light.o" "driller-lurker.o"
  ;; the slides (2026-12-21): Lost Precursor City's, unmodified
  "target-tube.o"
  "sunken-fish.o" "dragon-obs.o" "dragon-world.o" "dragon-village.o" "dragon-ship.o" "dragon-lurkers.o" "dragon-npcs.o" "dragon-flytrap.o" "dragon-sea.o" "dragon-mountain.o"
  ;; the storm toad (2026-12-21): Boggy Swamp's lightning-tongued lurker, unmodified, and the boss made of it
  "kermit.o" "dragon-toad.o"
  ;; the hanging spider (2026-12-21): Spider Cave's, unmodified (her babies' code too; she has none here)
  "junglesnake.o" "baby-spider.o" "mother-spider-h.o" "mother-spider-egg.o" "mother-spider-proj.o" "mother-spider.o"
  ;; the volcano crater: the Dark Eco Hydra fight and its course (2026-12-18)
  "dragon-steamcap.o" "dragon-crater.o" ;; the steam caps: their own file, Deep Space has them too
  ;; the rock spike golem (the author 2026-12-21): Snowy's ice lurker's code, unmodified, and its stone copy
  "ice-cube.o" "dragon-golem.o" "junglefish.o" "dragon-riverfish.o"
  ;; the mini Gol & Maia robot (the author 2026-12-22): its dragon-robot.o is in GAME.CGO (called in every level)
  "dragon-white.o"
  ;; the balloon lurkers (the author 2026-12-21): Misty's, unmodified, and their course; the sea mines: Lava Tube's chain mine
  "balloonlurker.o" "dragon-balloon.o" "dragon-tower.o" "bully.o"
  "dark-crystal.o"
  "dragon-critters.o"
  "dragon-lab.o"
  ;; the fisherman's fishing game (2026-12-20): its code, Jak's animations for it, the fish and the net
  "dragon-fish.o"
  "eichar-fish+0-ag.go"
  ;; the island's sea for the game's ocean renderer (tools/levelgen/dragon_ocean.py)
  "dragon-ocean.o"
  ;; the flut-flut: unmodified game code, as in SWA.DGO / SNO.DGO
  "blocking-plane.o"
  "flut-part.o"
  "flutflut.o"
  "target-flut.o"
  "eichar-flut+0-ag.go" "eichar-tube+0-ag.go"
  ;; Jak's swing-pole animations (target-pole-*): not in his always-loaded set; Boggy Swamp, Snowy
  ;; and Precursor Basin carry them too. Without them grabbing a swingpole crashes the game.
  "eichar-pole+0-ag.go"
  ;; Jak's (and Daxter's) "eaten by the plant boss" animations, as in JUB.DGO: the green eco boss swallows him with
  ;; them (drg-flytrap-eat; its gulp anim is named to match: main-plant-boss-kill)
  "plant-boss-main+0-ag.go"
  ;; the zoomer HUD (speedometer): zoomerhud. It must come BEFORE the level's first (tfrag) tpage, as in
  ;; FIC.DGO: texture-page-level-allocate only gives it its common VRAM slot then (texture.gc); after the
  ;; tfrag page it was loaded but never uploaded and the speedometer drew as a checkerboard.
  "tpage-1119.go"
  "tpage-398.go"
  "tpage-400.go"
  "tpage-399.go"
  "tpage-401.go"
  "tpage-1470.go"
  "puffer-ag.go"
  "flut-saddle-ag.go"
  "jak-white-ag.go" ;; the white eco Jak (drg-white-jak, dragon-white.gc)
  ;; (the lurker flut-flut statue moved to the zero-g level, the author 2026-12-25: ZRG.DGO)
  "spider-egg-ag.go"
  ;; Precursor Basin's dark plant, for drg-dark-plant (dragon-obs.gc)
  "dark-plant-ag.go"
  ;; the cave's blue eco iris door (Geyser Rock)
  "jng-iris-door-ag.go"
  ;; the eco switch room (2026-12-21): Forbidden Jungle's blue eco switch, and the Precursor button lift down behind it
  "eggtop-ag.go" "plat-button-ag.go"
  ;; (2026-12-28, the tester's log: 'art-group "generic-button" is not a valid file') the lab's raise-the-room chamber
  ;; button (dragon-lab.gc drg-lab-button, basebutton's own model, LPC's)
  "generic-button-ag.go"
  ;; playtest round 2026-12-11: the crater's hover platforms (Gol and Maia's Citadel), our volcano
  ;; pool surface (custom models with Misty's dark eco texture: dragon_pool*.py; Misty's own pool
  ;; mesh is a long strip that didn't fit the crater), and Sentinel Beach's eco vent rock
  "plat-citb-ag.go"
  "drg-pool-ag.go" "drg-pool-sheen-ag.go" "drg-pool-cave-ag.go" "drg-dark-fall-ag.go" "drg-door-fall-ag.go" "drg-eco-flow-ag.go" "drg-gem-ag.go" "drg-biggem-ag.go" "drg-glow-crystal-ag.go" "drg-ecovent-ag.go" "drg-golem-rock-ag.go" "drg-ice-cube-ag.go" "drg-ice-cube-break-ag.go"
  "drg-captain-ag.go" "drg-kiss-sticker-ag.go" "drg-dax-sticker-ag.go" "drg-grip-wrap-ag.go" "drg-rider-shield-ag.go" "drg-rider-helm-red-ag.go" "drg-rider-club-red-ag.go" "drg-rider-pad-l-ag.go" "drg-rider-pad-r-ag.go" "drg-rider-skull-ag.go" "drg-jaws-ag.go" "drg-ftrap-ag.go" "drg-ftrap-lawn-ag.go" "drg-arena-bloom-ag.go" "drg-sandshark-ag.go" "drg-blackshark-ag.go" "drg-revpaint-ag.go" "drg-keglog-ag.go" "drg-firepit-logs-ag.go" "drg-treasure-lid-ag.go" "drg-treasure-shovel-ag.go" "drg-tree-fruit-ag.go" "drg-hammock-palms-ag.go" "drg-hammock-ag.go" "drg-cross-palms-ag.go" "drg-driftwood-ag.go" "drg-bones-ag.go" "drg-whirlpool-ag.go" "drg-staff-ag.go" "drg-staff-bit-ag.go"
   ;; (2026-12-16) the fly trap's happy plant (Precursor Basin), its spike vine (Forbidden Jungle), the giant
   ;; tree's gulls (Sentinel Beach): were only in dragon.jsonc's art_groups - a debug build loads them
   ;; from disk (loado), a release build doesn't
   "happy-plant-ag.go" "darkvine-ag.go" "seagull-ag.go"
   ;; (2026-12-16) the Blue Sage's bucket water (Rock Village), real rippling water in Keira's bucket
   "water-anim-village2-ag.go" "drg-jak-bed-ag.go" "drg-dax-bed-ag.go" "drg-lamp-glass-ag.go" "drg-hut-glass-ag.go" "drg-dock-glass-ag.go" "drg-ship-ag.go" "drg-ship-gate-open-ag.go" "drg-ship-gate-shut-ag.go" "mistycannon-ag.go" "boatpaddle-ag.go" "windturbine-ag.go" "sack-ag.go" "race-ring-ag.go"
  "ecoventrock-ag.go"
  ;; 2026-12-11: the warp gate's button (Samos's hut) and the zoomer + Jak riding it
  "warp-gate-switch-ag.go"
  "drg-bully-ag.go" "drg-bully-chest-ag.go" "drg-bully-head-ag.go"
  "dark-crystal-ag.go"
  "drg-racer-ag.go"     ;; renamed copy (dragon_rename_art.py): 2026-12-15 repainted in Jak's colours (dragon_zoomer_tex.py)
  ;; 2026-12-13: Keira (drg-keira, in her hut) and her room's props (drg-revcycle, drg-hutlamp)
  "assistant-ag.go" "revcycleprop-ag.go" "hutlamp-ag.go"
  ;; 2026-12-19: the shell game: Rock Village's gambler and Sentinel Beach's hermit crab (drg-gambler, drg-shell-crab)
  "gambler-ag.go" "lurkercrab-ag.go"
  ;; 2026-12-21: Rock Village's Geologist (drg-geologist)
  "geologist-ag.go"
  ;; 2026-12-21: the citadel's final door, its power cells and the dead lift behind it (drg-cell-door)
  "power-left-ag.go" "power-right-ag.go" "powercellalt-ag.go" "sunken-elevator-ag.go"
  ;; Boggy Billy's hip hog Farthy by the hut (drg-hiphog)
  "billy-sidekick-ag.go"
  ;; 2026-12-14: Keira's display jars: the wooden log button in Snowy's fortress (snow-switch art) and the small white eco
  ;; (Gol and Maia's citadel top), for drg-pipe-jar and drg-white-eco (dragon-obs.gc)
  "snow-switch-ag.go" "light-eco-ag.go"
  ;; 2026-12-14: the mini Blue Sage levitator on Keira's shelf lifts a tiny Rock Village boulder (drg-levitator)
  "fireboulder-ag.go"
  "wedge-plat-ag.go"
  "wedge-plat-outer-ag.go"
  ;; 2026-12-14: Farthy's favourite snack (Boggy Billy's game's muffin), tossed to him (drg-hiphog-feed)
  "farthy-snack-ag.go"
  ;; 2026-12-15: the Misty dock - the fisherman's boat (village1) and the fisherman (Forbidden Jungle), drg-dock-prop
  "fishermans-boat-ag.go" "fisher-ag.go"
  ;; 2026-12-15: the piranha in Keira's bucket (Blue Sage's lab, drg-bucket-fish) and the final boss's red eco
  ;; bomb ring (redring, drg-redshot: the Red Rider's ground pound)
  "redring-ag.go"
  "eichar-racer+0-ag.go"
  ;; the final boss's green eco lurker and the plant boss's aphid, for drg-critter (dragon-obs.gc)
  "green-eco-lurker-ag.go"
  "aphid-lurker-ag.go"
  ;; Sentinel Beach's grotto pole, for drg-pole (dragon-obs.gc)
  "grottopole-ag.go"
  ;; 2026-12-12: the giant tree's blue eco platforms (Misty Island's plat-eco)
  "plat-eco-ag.go"
  ;; Sentinel Beach's pelican, asleep on the tree's second nest (drg-pelican)
  "drg-pelican-ag.go"   ;; renamed copy (dragon_rename_art.py)
  ;; the Dark Eco Hydra (2026-12-15): Sentinel Beach's sand snake (drg-hydra)
  "lurkerworm-ag.go"
  ;; the Venus Fly Trap (2026-12-15): Samos' hut plant (drg-flytrap)
  "evilplant-ag.go"
  ;; 2026-12-18: its hollow tree fight - the Forbidden Jungle plant boss (minis, wall leaves), Boggy's spikes,
  ;; Misty's kegs (drg-ftrap-mini / -leaf, drg-arena-spike, drg-boss-keg)
  "plant-boss-ag.go" "swamp-spike-ag.go" "tar-plat-ag.go" "snow-log-ag.go" "keg-ag.go"
  ;; the giant tree's foot (2026-12-15): Misty's see-saw, Spider Cave's web (renamed copy, dragon_rename_art.py)
  "teetertotter-ag.go"
  "drg-spiderwebs-ag.go"
  ;; the villages' oracle (drg-oracle; its statue is level mesh)
  "oracle-ag.go"
  ;; the game's ecovalve cap, on the arena's capped eco vents (drg-vent-cap)
  "ecovalve-ag.go"
  ;; 2026-12-12: Misty Island's bone lurker, for drg-bonelurker (the red eco bone lurker by the grotto)
  "bonelurker-ag.go"
  ;; 2026-12-12: the babaks manning the ships' cannons (drg-cannon-babak)
  "babak-ag.go"
  ;; 2026-12-12: the lurker yak (Sandover's yakow) and the lurker lightning mole (Precursor Basin's)
  ;; ...as renamed copies (their meshes renamed: tools/levelgen/dragon_rename_art.py, game.gp)
  "drg-yakow-ag.go"
  "drg-lightning-mole-ag.go"
  ;; 2026-12-13: their collars (the lurker puppy's, refitted) and the yak's red horn tips (custom models)
  "drg-collar-yak-ag.go" "drg-collar-mole-ag.go" "drg-horn-tips-ag.go"
  ;; 2026-12-14: the lurker pelican's collar
  "drg-collar-pelican-ag.go" "drg-lamp-shade-ag.go" "drg-title-glow-ag.go"
  ;; 2026-12-18: Misty's lurker shark, leaping under the ring race's final jump (drg-ring-shark)
  "sharkey-ag.go"
  ;; (2026-12-18) the crater fight's course: Boggy's balance platforms, LPC's steam caps
  "balance-plat-ag.go" "steam-cap-ag.go" "drg-cap-rock-ag.go"
  ;; 2026-12-22: the mini Gol & Maia robot and its pad
  "drg-robot-ag.go" "drg-robot-pad-ag.go" "drg-lab-stand-ag.go" "drg-lab-iriscol-ag.go" "drg-eggtop-white-ag.go" "drg-iris-door-white-ag.go" "drg-hub-rock-ag.go"
  ;; 2026-12-20: the glacier trooper's art (the machine a renamed copy, its snow painted out: dragon_ram_tex.py)
  "drg-ram-ag.go" "ram-boss-ag.go" "driller-lurker-ag.go" "kermit-ag.go" "mother-spider-ag.go" "junglesnake-ag.go" "baby-spider-ag.go" "plat-flip-ag.go" "breakaway-left-ag.go" "breakaway-mid-ag.go" "breakaway-right-ag.go" "fish-net-ag.go" "catch-fishc-ag.go" "catch-fishb-ag.go" "catch-fisha-ag.go" "sunkenfisha-ag.go" "drg-river-glow-ag.go" "drg-nufish-ag.go" "junglefish-ag.go" "balloonlurker-ag.go" "chainmine-ag.go" "double-lurker-ag.go" "double-lurker-top-ag.go" "snow-bunny-ag.go" "exit-chamber-ag.go" "citb-generator-ag.go" "citb-coil-ag.go" "citb-hose-ag.go" "lurkerm-tall-sail-ag.go" "lurkerm-piston-ag.go" "accordian-ag.go" "swamp-rat-ag.go" "swamp-rat-nest-ag.go" "water-anim-village1-ag.go"
  
  "drg-slide-eco-river-ag.go" "drg-slide-eco-green-ag.go"
  "drg-river-zap-0-ag.go" "drg-river-zap-1-ag.go" "drg-river-zap-2-ag.go" "drg-river-zap-3-ag.go" 
  "dragon.go"
  )
 )
