"""Register local buildprog actions when the gitignored scripts are present."""

Import("env")

env.SConscript("scripts/pre_buildfs.py", exports="env", must_exist=False)
env.SConscript("scripts/release.py", exports="env", must_exist=False)
