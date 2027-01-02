;; DGO for the "zerog" space level (local experiment).
;; Order: level code, tpages (village1's, as test-zone), art groups, level data.
;; robber/towertop/jak-white/warp-gate-switch/plat/plat-button art comes from the player's own
;; game; zrg-rock-ag and zrg-ring-ag are our custom models. evilbro/evilsis = Gol and Maia.
("ZRG.DGO"
 ("mistycannon.o" ;; Misty's cannon code: its sack bomb (mistycannon-missile) and muzzle blast, for zrg-cannon
  ;; (the Precursor robot's dragon-robot.o is in GAME.CGO now: it's called in every level)
  "dragon-steamcap.o" ;; Eco Island's volcano steam caps (Gol and Maia's rock on LPC's steam cap): the pit's geyser lifts
  "zerog-face.o"
  "zerog-obs.o"
  "zerog-lpc.o" ;; the Precursor chambers (Eco Island's lab <-> here)
  "tpage-398.go"
  "tpage-400.go"
  "tpage-399.go"
  "tpage-401.go"
  "tpage-1470.go"
  "robber-ag.go"
  "zrg-rock-ag.go"
  "zrg-ring-ag.go"
  "zrg-planet-ag.go" ;; Jak's world, turning (zrg-planet)
  "zrg-belt-ag.go" ;; the floating meteorite belt round the big arena (zrg-belt)
  "zrg-pool-cave-ag.go" ;; the arena pit's dark eco (Eco Island's volcano pool model)
  "towertop-ag.go"
  "jak-white-ag.go"
  "warp-gate-switch-ag.go"
  "plat-ag.go"
  "plat-button-ag.go"
  "evilbro-citadel-ag.go"
  "evilsis-citadel-ag.go"
  "zrg-gol-ag.go"
  "zrg-maia-ag.go"
  "flut-saddle-ag.go" "eichar-flut+0-ag.go" ;; the statue's skeleton + its animations (they ride in eichar-flut+0, linked into flut-saddle)
  "drglurkflut-ag.go" ;; the lurker flut-flut statue (zrg-lurk-flut), moved from Eco Island (the author 2026-12-25)
  "drg-lurk-spike-jaw-ag.go" "drg-lurk-spike-lshin-ag.go" "drg-lurk-spike-rshin-ag.go" ;; its teeth and shin spikes
  "zrg-collar-flut-ag.go" ;; and its lurker collar (the puppy's, refitted: tools/levelgen/dragon_collar.py)
  ;; the arena's 20-cell door (the citadel's 100-cell door, both halves), its sockets' cells, and the two oracles
  "power-left-ag.go" "power-right-ag.go" "powercellalt-ag.go" "oracle-ag.go"
  "muse-ag.go" ;; Misty Island's muse (zrg-muse)
  "rounddoor-ag.go" ;; Misty's round blue eco doors (zrg-rounddoor) in the arena's old doorways
  "ogreboss-ag.go" ;; Mountain Pass's Klaww and his boulders (zrg-klaww)
  "mistycannon-ag.go" "sack-ag.go" "babak-ag.go" ;; the arena's four cannons, their sack bombs and babak gunners
  ;; the stands' crowd (zrg-fan; robber and babak are above)
  "bonelurker-ag.go" "kermit-ag.go" "hopper-ag.go" "snow-bunny-ag.go" "yeti-ag.go" "lurkerpuppy-ag.go"
  "lurkercrab-ag.go" "green-eco-lurker-ag.go" "aphid-lurker-ag.go" "bully-ag.go" "double-lurker-ag.go" "swamp-rat-ag.go"
  "citb-sagecage-ag.go" "assistant-ag.go" ;; Keira caged over the upper pool (the citadel's sage cage)
  "zrg-launchpad-ag.go" "zrgpleco-ag.go" ;; the crossings: Gol and Maia's eco launchers (white copy, zerog_launchpad_tex.py), floating eco platforms (their symbol white)
  "drg-cap-rock-ag.go" ;; the pit's geyser lifts' rock (dragon_cap_rock.py)
  "drg-robot-ag.go" "redring-ag.go" ;; the robot (custom model) and its red bomb's ring
  "silodoor-ag.go" ;; the pit's cover (zrg-silo-cover): the final boss's silo doors
  "silostep-ag.go" ;; the stairs up to Keira after the fight (zrg-step): Misty's ambush steps
  "zrg-kiss-jak-ag.go" "zrg-kiss-kei-ag.go" "zrg-kiss-dax-ag.go" ;; the win cutscene's kiss: Jak and Keira's lean-in (the ending's), Daxter's "Yuck..."
  "exit-chamber-ag.go" "generic-button-ag.go" "sun-iris-door-ag.go" ;; the Precursor chambers (zerog-lpc.gc), their buttons and iris doors
  ;; (the author 2027-01-02: "Ive never seen him spawn them"): Gol's crystals, his centipede, Maia's barrel and the crystals'
  ;; eco were only in the jsonc's art_groups, not here, so players' games had no art for them (this PC loads loose .go)
  "dark-crystal-ag.go" "gnawer-ag.go" "darkecobarrel-ag.go" "light-eco-ag.go"
  "zerog.go"
  )
 )
