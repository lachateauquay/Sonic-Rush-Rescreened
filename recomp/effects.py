"""Attach the maintained scanout adapter to the pinned GPU2D renderer."""
from renderer_patch import apply_renderer_patch


def patch_effects(runner):
    apply_renderer_patch(runner, "gpu2d")
