"""Graph documents and property key authoring through the editor's public automation paths."""
import json
from pathlib import Path
import shutil

from LocalShadows import read_png


def check_animation_authoring(call, require, output):
    graph = {
        "InitialState": "Idle",
        "Parameters": [{"Name": "Speed", "Type": "Float", "Default": 0}],
        "States": [{"Name": "Idle", "Clip": "Idle"}, {"Name": "Walk", "Clip": "Walk"}],
        "Transitions": [{"From": "Idle", "To": "Walk", "Duration": .2,
                         "Conditions": [{"Parameter": "Speed", "Operator": "Greater", "Value": .5}]}],
    }
    path = "Assets/Authoring.banimgraph"
    call("asset.write", {"path": path, "content": json.dumps(graph)})
    state = call("editor.animation_graph", {"path": path})
    require(state["open"] and state["valid"] and not state["dirty"] and not state["externalChange"] and not state["error"], f"Graph did not open: {state}")
    call("editor.panel", {"name": "Animation Graph", "focus": True})
    call("editor.window_screenshot", {"path": str(Path(output, "animation-graph.png"))})
    call("asset.move", {"from": path, "to": "Assets/Moved.banimgraph"})
    require(call("editor.animation_graph")["path"] == "Assets/Moved.banimgraph", "Open graph did not follow asset.move")
    call("editor.animation_graph", {"path": "../Authoring.banimgraph"}, error="open a .banimgraph")
    call("editor.animation_graph", {"path": "Assets/Other.lua"}, error="open a .banimgraph")
    graph_file = Path(call("project.info")["directory"], "Assets/Moved.banimgraph")
    graph_file.write_text("{}", encoding="utf-8")
    call("asset.refresh", {"paths": ["Assets/Moved.banimgraph"]})
    broken = call("editor.animation_graph")
    require(broken["error"] and broken["externalChange"], f"Invalid graph reload was not reported: {broken}")
    graph_file.write_text(json.dumps(graph), encoding="utf-8")
    call("asset.refresh", {"paths": ["Assets/Moved.banimgraph"]})
    restored = call("editor.animation_graph")
    require(not restored["error"] and not restored["externalChange"], f"Fixed graph kept a stale error: {restored}")
    call("scene.new", {"empty": True})
    entity = call("entity.create", {"name": "AuthoredDoor"})["id"]
    call("editor.select", {"entity": entity})
    call("animation.key", {"entity": entity, "component": "Transform", "field": "Translation", "time": 0})
    call("editor.undo")
    call("assert.component", {"entity": entity, "component": "PropertyAnimation", "exists": False})
    call("editor.redo")
    require(len(call("component.get", {"entity": entity, "component": "PropertyAnimation"})["Tracks"][0]["Keys"]) == 1, "Redo did not restore first captured key")
    call("component.set", {"entity": entity, "component": "Transform", "data": {"Translation": [8, 4, 2]}})
    call("animation.key", {"entity": entity, "component": "Transform", "field": "Translation", "time": 1})
    call("editor.undo")
    require(len(call("component.get", {"entity": entity, "component": "PropertyAnimation"})["Tracks"][0]["Keys"]) == 1, "Undo did not remove time-1 key")
    call("editor.redo")
    require(len(call("component.get", {"entity": entity, "component": "PropertyAnimation"})["Tracks"][0]["Keys"]) == 2, "Redo did not restore time-1 key")
    call("animation.sample", {"entity": entity, "time": .5})
    call("assert.component", {"entity": entity, "component": "Transform", "fields": {"Translation": [4, 2, 1]}})
    call("editor.undo")
    call("assert.component", {"entity": entity, "component": "Transform", "fields": {"Translation": [8, 4, 2]}})
    call("editor.redo")
    call("assert.component", {"entity": entity, "component": "Transform", "fields": {"Translation": [4, 2, 1]}})
    # A track on another entity: capture records it, and scrubbing changes that entity and undoes.
    lamp = call("entity.create", {"name": "AuthoredLamp"})["id"]
    call("component.set", {"entity": lamp, "component": "PointLight", "data": {"Intensity": 1}})
    call("animation.key", {"entity": entity, "component": "PointLight", "field": "Intensity", "time": 0, "target": "AuthoredLamp"})
    call("component.set", {"entity": lamp, "component": "PointLight", "data": {"Intensity": 3}})
    call("animation.key", {"entity": entity, "component": "PointLight", "field": "Intensity", "time": 1, "target": lamp})
    tracks = call("component.get", {"entity": entity, "component": "PropertyAnimation"})["Tracks"]
    require(len(tracks) == 2 and tracks[1]["Target"] == lamp and len(tracks[1]["Keys"]) == 2, f"Target track was not captured: {tracks}")
    call("animation.sample", {"entity": entity, "time": .5})
    require(call("component.get", {"entity": lamp, "component": "PointLight"})["Intensity"] == 2, "A sample did not reach the target entity")
    call("editor.undo")
    require(call("component.get", {"entity": lamp, "component": "PointLight"})["Intensity"] == 3, "Undo did not restore the target entity")
    call("editor.panel", {"name": "Property Animation", "focus": True})
    call("editor.window_screenshot", {"path": str(Path(output, "property-animation.png"))})
    call("editor.animation_graph", {"close": True})
    check_joint_assets(call, require, output)
    check_limit_gizmos(call, require, output)


def check_limit_gizmos(call, require, output):
    """The cones and arcs of an IK chain's limits show for the selected entity, and only with their switch on."""
    project = Path(call("project.info")["directory"])
    shutil.copyfile(Path(__file__).resolve().parents[1] / "Data/Animation/Biped.gltf", project / "Assets/Limits.gltf")
    call("asset.refresh", {"paths": ["Assets/Limits.gltf"]})
    call("scene.new", {"empty": True})
    chain = {"Name": "Arm", "Type": "TwoBone", "Joint": "LeftHand",
             "JointLimits": [{"Joint": "LeftForeArm", "SwingAngle": 35, "TwistMin": -30, "TwistMax": 60}, {"Joint": "LeftHand", "SwingAngle": 25}]}
    rig = call("entity.create", {"name": "Limited", "components": {
        "Animator": {"Mesh": "Assets/Limits.gltf"}, "InverseKinematics": {"Chains": [chain]}}})["id"]
    other = call("entity.create", {"name": "Other"})["id"]
    call("editor.select", {"entity": rig})
    call("editor.camera", {"position": [0, 1.2, 3], "target": [0, 1.2, 0]})
    before = call("editor.viewport")
    call("editor.viewport", {"operation": "None", "grid": False, "selectionOutline": False, "animationGizmos": False})
    pictures = []
    for name in ("off", "on", "unselected"):
        path = Path(output, f"ik-limits-{name}.png")
        call("editor.screenshot", {"path": str(path), "width": 640, "height": 480})
        pictures.append(read_png(path)[2])
        call("editor.viewport", {"animationGizmos": True})
        if name == "on":
            call("editor.select", {"entity": other})
    require(sum(a != b for a, b in zip(pictures[0], pictures[1])) > 300, "The IK limits did not show")
    require(pictures[0] == pictures[2], "The IK limits show without a selection")
    call("editor.viewport", {key: before[key] for key in ("operation", "grid", "selectionOutline", "animationGizmos")})


def check_joint_assets(call, require, output):
    """The mask and joint map windows: what they open, what they read, and that they follow their files."""
    project = Path(call("project.info")["directory"])
    data = Path(__file__).resolve().parents[1] / "Data/Animation"
    for name in ("Biped.gltf", "UnrealRig.gltf", "MixamoRig.gltf"):
        shutil.copyfile(data / name, project / "Assets" / name)
    call("asset.refresh", {})
    call("scene.new", {"empty": True})

    # Masks: the Animator that uses the file names its model.
    mask = "Assets/Upper.banimmask"
    call("asset.write", {"path": mask, "content": json.dumps({"Joints": [{"Joint": "Spine", "Weight": 0.75}, {"Joint": "Gone"}]})})
    rig = call("entity.create", {"name": "MaskRig"})["id"]
    call("component.set", {"entity": rig, "component": "Animator", "data": {"Mesh": "Assets/Biped.gltf", "Layers": [{"Name": "Upper", "MaskAsset": mask}]}})
    state = call("editor.animation_mask", {"path": mask})
    require(state["open"] and state["valid"] and not state["dirty"] and state["joints"] == 2 and state["model"] == "Assets/Biped.gltf", f"Mask did not open: {state}")
    require(state["missing"] == ["Gone"], f"A joint the model lacks was not reported: {state}")
    marked = call("editor.animation_mask", {"select": "LeftForeArm"})
    require(marked["selected"] == "LeftForeArm", f"The joint was not marked: {marked}")
    call("editor.animation_mask", {"select": "Gone"}, error="has no joint 'Gone'")
    call("editor.window_screenshot", {"path": str(Path(output, "animation-mask.png"))})
    require(not call("editor.animation_mask", {"select": ""})["selected"], "The mark did not clear")
    call("editor.animation_mask", {"path": "../Upper.banimmask"}, error="is not a .banimmask file under Assets/")
    call("editor.animation_mask", {"path": "Assets/Upper.bjointmap"}, error="is not a .banimmask file under Assets/")
    require(not call("editor.animation_mask", {"model": ""})["model"], "The model did not clear")
    bad_model = call("editor.animation_mask", {"model": "Assets/Gone.gltf"})
    require("Cannot load the model" in bad_model["modelError"], f"A bad model was not reported: {bad_model}")
    call("editor.animation_mask", {"model": "Assets/Biped.gltf"})
    call("asset.move", {"from": mask, "to": "Assets/Moved.banimmask"})
    require(call("editor.animation_mask", {})["path"] == "Assets/Moved.banimmask", "Open mask did not follow asset.move")
    call("asset.move", {"from": "Assets/Biped.gltf", "to": "Assets/Hero.gltf"})
    require(call("editor.animation_mask", {})["model"] == "Assets/Hero.gltf", "The mask's model did not follow asset.move")
    mask_file = project / "Assets/Moved.banimmask"
    mask_file.write_text("{}", encoding="utf-8")
    call("asset.refresh", {"paths": ["Assets/Moved.banimmask"]})
    broken = call("editor.animation_mask", {})
    require(broken["error"] and broken["externalChange"], f"An invalid reload was not reported: {broken}")
    mask_file.write_text(json.dumps({"Joints": [{"Joint": "Chest"}]}), encoding="utf-8")
    call("asset.refresh", {"paths": ["Assets/Moved.banimmask"]})
    fixed = call("editor.animation_mask", {})
    require(not fixed["error"] and not fixed["externalChange"] and fixed["joints"] == 1 and not fixed["missing"], f"A fixed mask kept a stale state: {fixed}")
    require(not call("editor.animation_mask", {"close": True})["open"], "The mask window did not close")

    # Joint maps: the library that names the file gives both models, and the report reads the unsaved pairs.
    path = "Assets/Rig.bjointmap"
    call("asset.write", {"path": path, "content": json.dumps({"Joints": [{"Source": "mixamorig:LeftArm", "Target": "clavicle_l", "Offset": [0, 0, 25]}]})})
    hero = call("entity.create", {"name": "MapRig"})["id"]
    call("component.set", {"entity": hero, "component": "Animator", "data": {"Mesh": "Assets/UnrealRig.gltf", "ClipLibraries": [{"Mesh": "Assets/MixamoRig.gltf", "JointMap": path}]}})
    state = call("editor.joint_map", {"path": path})
    require(state["open"] and state["valid"] and state["source"] == "Assets/MixamoRig.gltf" and state["target"] == "Assets/UnrealRig.gltf", f"Joint map did not open: {state}")
    require(state["mapped"] > 10 and not state["warnings"], f"The report did not read the models: {state}")
    listed = call("editor.joint_map", {"listMatches": True})
    require(listed["dirty"] and listed["joints"] == listed["mapped"], f"Automatic matches were not listed: {listed}")
    require(listed["listed"]["added"] == listed["joints"] - 1 and not listed["listed"]["sharedNames"], f"listMatches did not say what it did: {listed}")
    call("editor.window_screenshot", {"path": str(Path(output, "joint-map.png"))})
    clip = json.loads((data / "MixamoRig.gltf").read_text(encoding="utf-8"))["animations"][0]["name"]
    playing = call("editor.joint_map", {"clip": clip})
    require(playing["clip"] == clip and not playing["clipError"], f"The preview clip did not play: {playing}")
    call("editor.window_screenshot", {"path": str(Path(output, "joint-map-clip.png"))})
    call("editor.joint_map", {"clip": "Gone"}, error="has no clip 'Gone'")
    require(not call("editor.joint_map", {"clip": ""})["clip"], "The preview clip did not clear")
    call("editor.joint_map", {"path": "Assets/Other.bjointmap"}, error="Save or Revert")
    call("editor.joint_map", {"close": True, "path": path})
    cleared = call("editor.joint_map", {"source": ""})
    require("mapped" not in cleared, f"A report without both models: {cleared}")
    call("editor.joint_map", {"listMatches": True}, error="both models")
    require(not call("editor.joint_map", {"close": True})["open"], "The joint map window did not close")
    # With no file open there is nothing to list into: the closed draft stays clean, and the next open works.
    closed = {"source": "Assets/MixamoRig.gltf", "target": "Assets/UnrealRig.gltf", "listMatches": True}
    call("editor.joint_map", closed, error="needs an open joint map")
    require(not call("editor.joint_map", {"close": True})["dirty"], "listMatches dirtied a closed draft")
    require(call("editor.joint_map", {"path": path})["open"], "A joint map did not open after a refused listMatches")
    call("editor.joint_map", {"close": True})

    # Reloading the project keeps a draft's unsaved edits; another project closes the draft, which belonged to this one.
    directory = call("project.info")["directory"]
    require(call("editor.joint_map", {"path": path, "listMatches": True})["dirty"], "listMatches left the draft clean")
    call("project.open", {"path": directory})
    call("editor.window_screenshot", {"path": str(Path(output, "joint-map-reloaded.png"))})
    require(call("editor.joint_map", {})["dirty"], "Reloading the project dropped the draft's edits")
    other = Path(output, "OtherProject")
    if not other.exists():
        call("project.create", {"path": str(other), "name": "Other"})
    call("project.open", {"path": str(other)})
    call("editor.window_screenshot", {"path": str(Path(output, "joint-map-closed.png"))})
    require(not call("editor.joint_map", {})["open"], "A draft outlived its project")
    call("project.open", {"path": directory})

    # The same report without the editor, from saved files.
    matched = call("animator.match_joints", {"source": "Assets/MixamoRig.gltf", "target": "Assets/UnrealRig.gltf", "jointMap": path})
    require(any(joint["target"] == "clavicle_l" and joint["match"] == "joint map" and joint["offset"] == [0, 0, 25] for joint in matched["joints"]), f"animator.match_joints missed the pair: {matched}")


def check_timeline_panels(call, require, output):
    """The dope sheet and a graph with placed states, for a look at the pictures; TimelineTests.cpp drives them."""
    call("scene.new", {"empty": True})
    keys = [{"Time": time, "Value": [value, value / 2, 0, 0]} for time, value in ((0, 0), (.4, 3), (.7, -1), (1, 0))]
    entity = call("entity.create", {"name": "Timeline", "components": {
        "Mesh": {"Mesh": "builtin://Cube"},
        "Animator": {"Events": [{"Clip": "", "Time": .5, "Name": "Step"}]},
        "PropertyAnimation": {"Duration": 2, "Tracks": [{"Component": "Transform", "Field": "Translation", "Keys": keys},
                                                        {"Component": "Transform", "Field": "Scale", "Keys": [{"Time": .5, "Value": [1, 1, 1, 0]}]}]}}})["id"]
    call("editor.select", {"entity": entity})
    placed = {"InitialState": "Idle", "States": [{"Name": "Idle", "Clip": "", "Position": [0, 0]}, {"Name": "Run", "Clip": "", "Position": [260, 90]}],
              "Transitions": [{"From": "Idle", "To": "Run"}]}
    path = "Assets/Placed.banimgraph"
    call("asset.write", {"path": path, "content": json.dumps(placed)})
    state = call("editor.animation_graph", {"path": path})
    require(state["open"] and state["valid"] and not state["dirty"], f"Graph with placed states did not open clean: {state}")
    call("editor.panel", {"name": "Animation Graph", "focus": True})
    call("editor.panel", {"name": "Property Animation", "focus": True})
    call("editor.viewport")
    call("editor.window_screenshot", {"path": str(Path(output, "timeline.png"))})
    call("editor.animation_graph", {"close": True})
    call("asset.delete", {"path": path})
