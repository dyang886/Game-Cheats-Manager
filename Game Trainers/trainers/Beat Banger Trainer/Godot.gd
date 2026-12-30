extends Node
# Godot.gd
# Beat Banger's cheats. GodotBridge compiles this in the running game, together with GodotPayload.gd,
# and adds it to the scene tree, so it uses the game's own autoloads and classes by name. The
# functions trainer.h calls return "OK" or the reason they refused.
#
# A level is one scene, game.tscn. Its notes tell the rest of it what happened through the
# NoteDetector's signals: Hud/Lives takes the hearts, and the scene itself keeps the list of hits and
# misses the grade comes from. The level ends when GameStateManager emits level_passed or level_failed.

const LEVEL_SCENE := "res://src/scenes/game.tscn"

var _money := -1 # what to hold the money at; -1 while the cheat is off
var _god_mode := false
var _perfect_misses := false


func _process(_delta: float) -> void:
	if _money >= 0: _hold_money()
	if _god_mode: _protect()


## The level being played, or null in the menus and while one loads.
func _level() -> Node:
	var scene: Node = get_tree().current_scene
	if scene == null or scene.scene_file_path != LEVEL_SCENE or not scene.is_node_ready(): return null
	return scene


# ================================================================================================
# Set Money
# ================================================================================================

func set_money(enable: bool, value: int) -> String:
	_money = value if enable else -1
	return "OK"


func _hold_money() -> void:
	var player: Variant = SaveManager.data.get("player")
	if not player is Dictionary: return # the save is not loaded yet
	if player.get("money") == _money: return
	player["money"] = _money
	# A purchase saves the lowered amount before it can be put back, and the game does not save on exit.
	SaveManager.save_game()

	# The shop only reads the amount when it opens and after a purchase.
	for shown: PlayerCash in get_tree().root.find_children("*", "PlayerCash", true, false):
		shown.update()


# ================================================================================================
# God Mode
# ================================================================================================
# A miss takes Lives.damage hearts, so with that at 0 it takes none. The modifier that allows no miss
# has no hearts to take: there the scene itself emits level_failed, so that signal reaches nobody
# while the cheat is on.
#
# A note that has passed unhit says so with EventManager.note_late, and the NoteDetector makes that a
# miss. With misses counted as perfect hits, _hit_late() hears it instead. A press with no note to hit
# is a miss of its own, note_absent, which then reaches nobody either.
#
# What was there before is kept on the level's nodes, and goes with them.

func god_mode(enable: bool, perfect_misses: bool) -> String:
	_god_mode = enable
	_perfect_misses = perfect_misses
	if not enable: _unprotect()
	return "OK"


func _protect() -> void:
	var level: Node = _level()
	if level == null: return
	var lives := level.get_node_or_null("Hud/Lives") as GameLives
	var state := level.get_node_or_null("%GameStateManager") as GameStateManager
	var detector := level.get_node_or_null("NoteDetector") as NoteDetector
	if lives == null or state == null or detector == null or not "damage" in lives:
		report_frame_failure("This version of the game is not supported.")
		return

	if not lives.has_meta("gcm_damage"):
		lives.set_meta("gcm_damage", lives.damage)
		lives.damage = 0
	_silence(state.level_failed, state, "gcm_failed")
	if _perfect_misses:
		_silence(detector.note_absent, detector, "gcm_absent")
		_silence(EventManager.note_late, detector, "gcm_late")
		if not EventManager.note_late.is_connected(_hit_late): EventManager.note_late.connect(_hit_late)


func _unprotect() -> void:
	if EventManager.note_late.is_connected(_hit_late): EventManager.note_late.disconnect(_hit_late)
	var level: Node = _level()
	if level == null: return
	var lives := level.get_node_or_null("Hud/Lives") as GameLives
	var state := level.get_node_or_null("%GameStateManager") as GameStateManager
	var detector := level.get_node_or_null("NoteDetector") as NoteDetector
	if lives != null and lives.has_meta("gcm_damage"):
		lives.damage = lives.get_meta("gcm_damage")
		lives.remove_meta("gcm_damage")
	if state != null: _unsilence(state.level_failed, state, "gcm_failed")
	if detector != null:
		_unsilence(detector.note_absent, detector, "gcm_absent")
		_unsilence(EventManager.note_late, detector, "gcm_late")


## Disconnects every listener of the game's from a signal and keeps them on keeper, a node of the
## level, under key. _hit_late() stays connected from one level to the next, and is not one of them.
func _silence(source: Signal, keeper: Node, key: String) -> void:
	if keeper.has_meta(key): return
	var listeners: Array = source.get_connections().filter(func(listener): return listener["callable"].get_object() != self)
	keeper.set_meta(key, listeners)
	for listener: Dictionary in listeners: source.disconnect(listener["callable"])


func _unsilence(source: Signal, keeper: Node, key: String) -> void:
	if not keeper.has_meta(key): return
	for listener: Dictionary in keeper.get_meta(key): source.connect(listener["callable"], listener["flags"])
	keeper.remove_meta(key)


## Hits a note that has passed the way the game's own autoplay hits one, NoteDetector's
## simulate_auto_hits(). A held note then holds itself to its end.
func _hit_late(note: BaseNote) -> void:
	var level: Node = _level()
	if level == null or not GameManager.active: return
	var detector := level.get_node_or_null("NoteDetector") as NoteDetector
	if detector == null: return

	var input_type: int = note.data["input_type"]
	if note is HoldNote:
		detector.hit_hold(note, 0.0)
		(note as HoldNote).start_hold()
		detector.get_particles(input_type).hold_particles.emitting = true
	else:
		detector.hit_note(note, 0.0)
		detector.animate(input_type)


# ================================================================================================
# Finish Level Perfectly
# ================================================================================================
# The game works the result out from GameManager's score, combo and list of hits when the level is
# passed. So those are made what a perfect run leaves behind, and the level is passed the way the game
# passes it: the grade, the payout, the unlocks and the save are all its own doing.

func finish_level() -> String:
	var level: Node = _level()
	if level == null or not GameManager.active: return "Please start a level first."

	var pause_menu := level.get_node_or_null("PauseMenu") as PauseMenu
	var detector := level.get_node_or_null("NoteDetector") as NoteDetector
	var music := level.get_node_or_null("%Music") as GameMusic
	var state := level.get_node_or_null("%GameStateManager") as GameStateManager
	var outro: Node = level.get_node_or_null("Stage/VideoPlayer")
	if pause_menu == null or detector == null or music == null or state == null or outro == null:
		return "This version of the game is not supported."
	# Three seconds after Resume the pause menu flips the pause, whatever has happened by then.
	if pause_menu.count_down_animation_player.is_playing(): return "The level is resuming. Try again in a moment."
	if outro.character.playing_legacy_cum_scene: return "The level is already ending."

	var hits: Array = _perfect_hits()
	if hits.is_empty(): return "This level has no notes."

	# The game pauses itself when it loses the focus, as it does to a click on the trainer.
	get_tree().paused = false
	pause_menu.hide()

	# The level goes on for another tenth of a second. Nothing may be hit, missed or played in it, and
	# it must not end a second time by itself.
	detector.set_process(false)
	for input_type in 4: detector.get_particles(input_type).hold_particles.emitting = false
	for note: BaseNote in GameManager.active_notes.duplicate():
		note.disable()
		Util.free_node(note)
	music.lead_in_timer.stop()
	music.waiting = false
	outro.outro_played = true
	outro.video.stop()
	outro.final_audio_player.stop()

	GameManager.registered_notes = hits
	GameManager.combo = hits.size()
	GameManager.max_combo = hits.size()
	GameManager.score = _perfect_score(hits.size())
	GameManager.last_note_hit = true
	GameManager.clean_game = true # false in a hands-free run, which the game does not save
	state.level_passed.emit()
	return "OK"


func _is_hold(note: Dictionary) -> bool:
	return note.get("note_modifier") == GameManager.NOTETYPE.HOLD


## What the list of hits holds after a perfect run: a held note counts at its start and at its end.
func _perfect_hits() -> Array:
	var hits: Array = []
	for note: Dictionary in Difficulty.get_chart_notes():
		var hit: Dictionary = note.duplicate()
		hit["accuracy"] = GameManager.ACCURACY.PERFECT
		hits.append(hit)
		if _is_hold(note) or note.get("note_modifier") == GameManager.NOTETYPE.AUTO_HOLD: hits.append(hit)
	return hits


## Each hit scores the same, and a held note also scores on every frame it is held, rounded up: how
## much that comes to depends on the frame rate, so it is worked out for the game's present one.
func _perfect_score(hits: int) -> int:
	var held := 0.0
	for note: Dictionary in Difficulty.get_chart_notes():
		if _is_hold(note): held += maxf(0.0, note.get("hold_end_timestamp", note["timestamp"]) - note["timestamp"])

	var frame_rate: float = maxf(1.0, Engine.get_frames_per_second())
	var hit_score := int(GameManager.score_amounts[GameManager.ACCURACY.PERFECT] * GameManager.score_base_multiplier)
	return hits * hit_score + roundi(held * frame_rate) * ceili(100.0 / frame_rate)
