"""Attach the maintained scanout adapter to the pinned GPU2D renderer."""
from bank_hooks import patch_banks
from renderer_patch import apply_renderer_patch


def patch_effects(runner):
    apply_renderer_patch(runner, "gpu2d")
    patch_banks(runner.parents[1] / "title-banks")
