#!/usr/bin/env python3
import pathlib, sys

NL = chr(10)
BS = chr(92)
src = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8")
lines = src.splitlines(keepends=True)

# 1. Include <pthread.h> after the first #include
did_inc = False
for i, line in enumerate(lines):
    if line.lstrip().startswith("#include <"):
        lines[i] = line + "#include <pthread.h>" + NL
        did_inc = True
        break
assert did_inc, "first #include not found"

# 2. In eagl_enter(), only set current = e when hakios_gl_make_current() succeeds
did_enter = False
for i, line in enumerate(lines):
    if "if (!hakios_gl_make_current(e->gl)) {" in line:
        ind = line[:len(line) - len(line.lstrip())]
        end = i + 1
        while end < len(lines) and "current = e;" not in lines[end]:
            end += 1
        assert end < len(lines), "current = e not found in eagl_enter"
        lines[i:end + 1] = [
            ind + "if (hakios_gl_make_current(e->gl)) {" + NL,
            ind + "        current = e;" + NL,
            ind + "} else {" + NL,
            ind + "        static unsigned bind_fail_logs;" + NL,
            ind + "        if (++bind_fail_logs <= 5) {" + NL,
            ind + "                say(\"hakios-gl: the context cannot be made current" + BS + "n\");" + NL,
            ind + "        }" + NL,
            ind + "}" + NL,
        ]
        did_enter = True
        break
assert did_enter, "eagl_enter make_current not found"

# 3. In eagl_leave() and eagl_missing(), unbind on ANY thread when outside a frame
did_leave = False
in_leave = False
for i, line in enumerate(lines):
    if line.startswith("eagl_leave("):
        in_leave = True
    elif in_leave and line.rstrip() == "}":
        lines[i] = (
            "        if (current == e && !e->in_frame) {" + NL
            + "                hakios_gl_make_current(NULL);" + NL
            + "                current = NULL;" + NL
            + "        }" + NL
            + line
        )
        did_leave = True
        break
assert did_leave, "eagl_leave end not found"

did_missing = False
in_missing = False
for i, line in enumerate(lines):
    if line.startswith("eagl_missing("):
        in_missing = True
    elif in_missing and "return 0;" in line:
        ind = line[:len(line) - len(line.lstrip())]
        lines[i] = (
            ind + "if (current == e && !e->in_frame) {" + NL
            + ind + "        hakios_gl_make_current(NULL);" + NL
            + ind + "        current = NULL;" + NL
            + ind + "}" + NL
            + line
        )
        did_missing = True
        break
assert did_missing, "eagl_missing return 0 not found"

# 4. Unbind on early return NO paths inside my_texImageIOSurface and my_attachImage
in_ios = False
seen_enter = False
early_patched = 0
for i, line in enumerate(lines):
    if line.startswith("my_texImageIOSurface(") or line.startswith("my_attachImage("):
        in_ios = True
        seen_enter = False
    elif in_ios and line.rstrip() == "}":
        in_ios = False
        seen_enter = False
    elif in_ios:
        if "eagl_enter(" in line:
            seen_enter = True
        elif seen_enter and line.strip() == "return NO;":
            ind = line[:len(line) - len(line.lstrip())]
            lines[i] = (
                ind + "if (current == e && !e->in_frame) { hakios_gl_make_current(NULL); current = NULL; }" + NL
                + line
            )
            early_patched += 1
assert early_patched >= 1, "no early return NO patched in my_attachImage/my_texImageIOSurface"

# 5. Unbind at end of my_initWithAPI()
did_unbind = False
for i, line in enumerate(lines):
    if "GL_SHADING_LANGUAGE_VERSION" in line:
        for j in range(i + 1, min(i + 5, len(lines))):
            if "return self;" in lines[j]:
                ind = lines[j][:len(lines[j]) - len(lines[j].lstrip())]
                lines[j] = ind + "hakios_gl_make_current(NULL);" + NL + ind + "current = NULL;" + NL + lines[j]
                did_unbind = True
                break
        if did_unbind:
            break
assert did_unbind, "my_initWithAPI return self not found"

# 6. Cap shader compile error logging at 10
did_cap = False
in_compile = False
for i, line in enumerate(lines):
    if "my_glCompileShader(" in line:
        in_compile = True
    elif in_compile and "if (!good) {" in line:
        ind = line[:len(line) - len(line.lstrip())]
        lines[i] = (
            line
            + ind + "        static unsigned bad_shader_logs;" + NL
            + ind + "        if (++bad_shader_logs > 10) {" + NL
            + ind + "                EAGL_LEAVE(e, 0x12a8);" + NL
            + ind + "                return;" + NL
            + ind + "        }" + NL
        )
        did_cap = True
        break
assert did_cap, "my_glCompileShader if (!good) not found"

# 7. Unbind EGL context at the end of frame_end()
did_frame_unbind = False
for i, line in enumerate(lines):
    if "e->upload_bytes = e->attaching = e->flushing = 0;" in line:
        ind = line[:len(line) - len(line.lstrip())]
        lines[i] = (
            line
            + ind + "if (current == e) {" + NL
            + ind + "        hakios_gl_make_current(NULL);" + NL
            + ind + "        current = NULL;" + NL
            + ind + "}" + NL
        )
        did_frame_unbind = True
        break
assert did_frame_unbind, "frame_end tail not found"

# 8. Hook +[EAGLContext setCurrentContext:] to unbind on nil (never eagerly bind)
did_sc_fn = False
for i, line in enumerate(lines):
    if line.startswith("display_waits("):
        hook_fn = (
            "static BOOL (*orig_setCurrentContext)(id, SEL, id);" + NL
            + "static BOOL my_setCurrentContext(id self, SEL selector, id context) {" + NL
            + "        BOOL ok = orig_setCurrentContext ? orig_setCurrentContext(self, selector, context) : YES;" + NL
            + "        if (context == nil && current != NULL) {" + NL
            + "                hakios_gl_make_current(NULL);" + NL
            + "                current = NULL;" + NL
            + "        }" + NL
            + "        return ok;" + NL
            + "}" + NL + NL
        )
        lines[i - 1] = hook_fn + lines[i - 1]
        did_sc_fn = True
        break
assert did_sc_fn, "display_waits not found"

did_sc_reg = False
for i, line in enumerate(lines):
    if "methods of EAGLContext are ours" in line:
        ind = line[:len(line) - len(line.lstrip())]
        reg = (
            ind + "{" + NL
            + ind + "        SEL sc_sel = sel_registerName(\"setCurrentContext:\");" + NL
            + ind + "        Method sc_m = class_getClassMethod(class, sc_sel);" + NL
            + ind + "        if (sc_m != NULL) {" + NL
            + ind + "                orig_setCurrentContext = (BOOL (*)(id, SEL, id))method_setImplementation(sc_m, (IMP)my_setCurrentContext);" + NL
            + ind + "                say(\"hakios-gl: +[EAGLContext setCurrentContext:] (%s) replaced" + BS + "n\", method_getTypeEncoding(sc_m));" + NL
            + ind + "        }" + NL
            + ind + "}" + NL
        )
        lines[i] = reg + line
        did_sc_reg = True
        break
assert did_sc_reg, "install summary line not found"

# 9. In target_to_surface(), use kIOSurfaceLockAvoidSync (2u) for GPU-rendered seed bumps
in_tts = False
tts_patched = 0
for i, line in enumerate(lines):
    if line.startswith("target_to_surface("):
        in_tts = True
    elif in_tts and line.startswith("}"):
        in_tts = False
    elif in_tts and ("IOSurfaceLock(surface, 0, NULL)" in line or "IOSurfaceUnlock(surface, 0, NULL)" in line):
        if tts_patched < 4:
            lines[i] = line.replace("(surface, 0, NULL)", "(surface, 2u, NULL)")
            tts_patched += 1
assert tts_patched == 4, f"expected 4 lock/unlock replacements in target_to_surface, got {tts_patched}"

pathlib.Path(sys.argv[2]).write_text("".join(lines), encoding="utf-8")
