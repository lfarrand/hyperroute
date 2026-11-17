"""KiCad action plugin: route the open board with kicad-router in one click."""
try:
    from .action import AutorouterAction

    AutorouterAction().register()
except Exception as e:  # never break the PCB editor's plugin loading
    import sys

    print("kicad_autorouter: plugin not loaded: %s" % e, file=sys.stderr)
