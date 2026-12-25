"""Stage module: native C++ audio workspace built into the Godot engine."""


def can_build(env, platform):
    return platform in ("windows", "linuxbsd", "macos")


def configure(env):
    pass
