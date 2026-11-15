import sys
import importlib
import traceback

scripts_dir = r"d:\TruckRoadMP\map_project\scripts"
if scripts_dir not in sys.path:
    sys.path.insert(0, scripts_dir)

try:
    import stage1_core_terrain_and_sectors
    import stage2_roads_and_roundabouts
    import stage3_excavated_roadworks_and_bumps
    import stage4_wooden_and_concrete_bridges
    import stage5_signs_signals_scenery_and_hub
    import package_ets2_scs_mod

    print(">>> Running Stage 1...")
    stage1_core_terrain_and_sectors.run_stage1()
    print(">>> Running Stage 2...")
    stage2_roads_and_roundabouts.run_stage2()
    print(">>> Running Stage 3...")
    stage3_excavated_roadworks_and_bumps.run_stage3()
    print(">>> Running Stage 4...")
    stage4_wooden_and_concrete_bridges.run_stage4()
    print(">>> Running Stage 5...")
    stage5_signs_signals_scenery_and_hub.run_stage5()
    print(">>> Running Stage 6 (.scs packaging)...")
    package_ets2_scs_mod.build_scs_archive()
    print(">>> ALL V4.0 STAGES COMPLETED SUCCESSFULLY!")
except Exception as e:
    print(">>> ERROR DURING V4.0 BUILD:")
    traceback.print_exc()
    sys.exit(1)
