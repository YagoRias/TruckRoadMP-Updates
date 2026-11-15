import bpy

def _init_mcp_and_viewport():
    try:
        bpy.ops.blendermcp.start_server()
        print("[TRMP] BlenderMCP server started on port 9876.")
    except Exception as e:
        print("[TRMP] Could not start BlenderMCP server:", e)
    try:
        for window in bpy.context.window_manager.windows:
            for area in window.screen.areas:
                if area.type == 'VIEW_3D':
                    for space in area.spaces:
                        if space.type == 'VIEW_3D':
                            space.shading.type = 'MATERIAL'
                            space.clip_start = 0.5
                            space.clip_end = 8000.0
    except Exception as e:
        print("[TRMP] Viewport setup warning:", e)
    return None

bpy.app.timers.register(_init_mcp_and_viewport, first_interval=1.0)
