"""
PlatformIO pre-build script: apply CrossPoint's JPEGDEC patches via `git apply`.

The upstream JPEGDEC pin still has the wild-pointer + DC-write bugs in
JPEGDecodeMCU_P that surface when EIGHT_BIT_GRAYSCALE decodes a 3-component
progressive JPEG (each Y MCU drags two MCU_SKIP calls behind it for Cb/Cr).
The patches in `lib/crosspoint/tools/jpegdec_patches/` carry the fix; this
script applies each one against the current env's libdep working tree.

Each patch's idempotency is decided by git itself:
  * `git apply --check --reverse` succeeds  -> already applied, skip
  * `git apply --check`            succeeds  -> apply
  * neither succeeds                          -> abort the build

Patches are one-commit-per-fix files (see the file headers for context),
applied in lexical order.
"""

Import("env")  # noqa: F821 (SCons-injected global)
import os
import subprocess
import sys


# MECK-PORT: patches vendored under lib/crosspoint/tools instead of scripts/.
PATCH_DIR = os.path.join(
    env["PROJECT_DIR"], "lib", "crosspoint", "tools", "jpegdec_patches"
)  # noqa: F821


def patch_jpegdec(env):
    # Scope to the env being built: other envs' libdeps are not this build's
    # concern, and a diverged pin there must not abort this variant.
    jpeg_dir = os.path.join(env["PROJECT_DIR"], ".pio", "libdeps", env["PIOENV"], "JPEGDEC")
    if not os.path.isdir(jpeg_dir):
        return  # env doesn't consume JPEGDEC
    if not os.path.isdir(os.path.join(jpeg_dir, ".git")):
        # A gitless checkout (stripped CI cache, tarball install) can't be
        # patched by git apply -- shipping the unpatched decoder means the
        # progressive-JPEG wild-pointer bugs come back silently. Fail loudly.
        sys.stderr.write(
            "ERROR: %s exists without .git metadata; JPEGDEC patches cannot be "
            "applied. Reinstall the libdep (pio pkg install) or vendor a "
            "patched checkout.\n" % jpeg_dir
        )
        raise SystemExit(1)
    for patch in _patch_files():
        _apply_one(jpeg_dir, patch)


def _patch_files():
    if not os.path.isdir(PATCH_DIR):
        raise RuntimeError(
            "JPEGDEC patches missing -- aborting build (expected directory %s)"
            % PATCH_DIR
        )
    patches = sorted(
        os.path.join(PATCH_DIR, name)
        for name in os.listdir(PATCH_DIR)
        if name.endswith(".patch")
    )
    if not patches:
        raise RuntimeError(
            "JPEGDEC patches missing -- aborting build (no .patch files in %s)"
            % PATCH_DIR
        )
    return patches


def _apply_one(jpeg_dir, patch_path):
    name = os.path.basename(patch_path)
    if _check_apply(jpeg_dir, patch_path, reverse=True).returncode == 0:
        return  # already applied
    forward = _check_apply(jpeg_dir, patch_path, reverse=False)
    if forward.returncode != 0:
        # Not applied, not appliable -- the libdep source has diverged from
        # what the patch expects. Don't write a half-patched file.
        sys.stderr.write(
            "ERROR: JPEGDEC patch %s does not apply cleanly:\n%s%s\n"
            % (name, forward.stdout, forward.stderr)
        )
        raise SystemExit(1)
    subprocess.run(["git", "apply", patch_path], cwd=jpeg_dir, check=True)
    print("Applied JPEGDEC patch: %s" % name)


def _check_apply(jpeg_dir, patch_path, *, reverse):
    cmd = ["git", "apply", "--check"]
    if reverse:
        cmd.append("--reverse")
    cmd.append(patch_path)
    return subprocess.run(cmd, cwd=jpeg_dir, capture_output=True, text=True)


patch_jpegdec(env)  # noqa: F821
