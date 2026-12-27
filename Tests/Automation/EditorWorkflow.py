"""Copy and paste, folder moves, imports and search in the real editor (shared with the viewport harness)."""
from pathlib import Path


def check_editor_workflow(call, require, output, project):
    call("scene.new", {"empty": True})
    call("asset.write", {"path": "Assets/Workflow/Spin.lua", "content": "return {}"})
    room = call("entity.create", {"name": "Room", "components": {"Transform": {"Translation": [5, 0, 0]}}})["id"]
    lamp = call("entity.create", {"name": "Lamp", "parent": room, "components": {"PointLight": {}, "Script": {"Script": "Assets/Workflow/Spin.lua"}}})["id"]

    before = call("editor.history")["entries"]
    document = call("entity.copy", {"entities": [lamp]})
    require(call("editor.history")["entries"] == before, "Copying made an undo entry")
    pasted = call("entity.paste", {"data": document, "parent": room})["entities"]
    require(len(pasted) == 1 and pasted[0]["parent"] == room and pasted[0]["id"] != lamp, f"Paste returned {pasted}")
    require(call("editor.history")["undo"] == "Paste Entities", "Paste has no undo label")
    call("editor.undo")
    require(call("scene.info")["entities"] == 2, "Undo left pasted entities")

    # Undo entries hold paths as they were: what they bring back must name the moved file.
    call("component.remove", {"entity": lamp, "component": "Script"})
    moved = call("asset.move_folder", {"from": "Assets/Workflow", "to": "Assets/Moved/Workflow"})
    require(moved["files"] == ["Assets/Moved/Workflow/Spin.lua"], f"Folder move returned {moved}")
    call("editor.undo")
    script = call("entity.get", {"entity": lamp})["Components"]["Script"]["Script"]
    require(script == "Assets/Moved/Workflow/Spin.lua", f"Undo restored a dead path: {script}")

    outside = Path(project).parent / (Path(project).name + "-import")
    try:
        outside.mkdir()
        (outside / "Dropped.lua").write_text("return {}")
        imported = call("asset.import", {"files": [str(outside)], "folder": "Assets/Moved"})["files"]
        require(imported == [f"Assets/Moved/{outside.name}/Dropped.lua"], f"Import returned {imported}")
        call("asset.import", {"files": [str(outside)], "folder": "Assets/Moved"}, error="exist already")
    finally:
        for file in outside.glob("*"):
            file.unlink()
        outside.rmdir()

    call("editor.panel", {"name": "Viewport", "search": "x"}, error="no search")
    call("editor.panel", {"name": "Hierarchy", "search": "c:light"})
    call("editor.panel", {"name": "Content Browser", "search": ".LUA", "focus": True})
    call("editor.viewport")
    call("editor.window_screenshot", {"path": str(Path(output, "workflow-search.png"))})
    call("editor.panel", {"name": "Hierarchy", "search": ""})
    call("editor.panel", {"name": "Content Browser", "search": ""})
    call("editor.viewport")
    call("editor.window_screenshot", {"path": str(Path(output, "workflow-browse.png"))})
