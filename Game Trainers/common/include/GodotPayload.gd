# GodotPayload.gd
# The part of a Godot payload that is the same in every game. GodotBase.h joins it to the end of the
# trainer's Godot.gd, so both are one script: this file has no "extends", and is indented with tabs as
# Godot.gd has to be. Godot.gd holds the cheats; this holds how they reach the trainer.
#
#   log_line()               a line for the trainer's console.
#   report_frame_failure()   a held cheat's upkeep in _process() failed.
#
# What travels where is PayloadChannel.h: what a cheat's function returns is its call's answer - "OK",
# "OK:<data>" when there is something to show, or the reason it refused - and GodotBridge carries the
# log and later failures to the trainer.

var _gcm_events: PackedStringArray = []
var _gcm_reported: Dictionary = {}


## A line for the trainer's console.
func log_line(text: String) -> void:
	_gcm_events.append("L" + text)


## A held cheat's upkeep failed, which has no call to answer: the trainer shows "A cheat stopped
## working." with the reason, once for each different one.
func report_frame_failure(reason: String) -> void:
	if _gcm_reported.has(reason): return
	_gcm_reported[reason] = true
	_gcm_events.append("F" + reason)


## The oldest of the above not taken yet, or "". GodotBridge.cpp asks.
func gcm_take_event() -> String:
	if _gcm_events.is_empty(): return ""
	var event: String = _gcm_events[0]
	_gcm_events.remove_at(0)
	return event
