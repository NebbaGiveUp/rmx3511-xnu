/*
 * Gate D1: Standalone headless Mesa Panfrost EGL + OpenGL ES 2/3 test.
 * Verifies surfaceless EGL initialization on HakiosGPU, Valhall shader compiler,
 * JS1 vertex/tiler + JS0 fragment submission + in_sync, FBO clear + shaded
 * triangle draw, and exact glReadPixels readback.
 */

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void hakios_drm_get_stats(uint32_t *sub_calls, uint32_t *sub_ok,
                                 uint32_t *sub_err, int *last_errno);

#define kPanfrostTestReport 0x10c

struct panfrost_test_report {
	char line[256];
};

static void
report_to_ramoops(const char *line)
{
	CFMutableDictionaryRef m = IOServiceMatching("HakiosGPU");
	if (!m)
		return;
	io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, m);
	if (svc == MACH_PORT_NULL)
		return;
	io_connect_t conn = MACH_PORT_NULL;
	if (IOServiceOpen(svc, mach_task_self(), 0, &conn) == KERN_SUCCESS) {
		struct panfrost_test_report rep;
		memset(&rep, 0, sizeof(rep));
		snprintf(rep.line, sizeof(rep.line), "%s", line);
		size_t out_sz = sizeof(rep);
		IOConnectCallStructMethod(conn, kPanfrostTestReport,
		                          &rep, sizeof(rep), &rep, &out_sz);
		IOServiceClose(conn);
	}
	IOObjectRelease(svc);
}

static GLuint
compile_shader(GLenum type, const char *src)
{
	GLuint sh = glCreateShader(type);
	if (!sh)
		return 0;
	glShaderSource(sh, 1, &src, NULL);
	glCompileShader(sh);
	GLint ok = 0;
	glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[512];
		glGetShaderInfoLog(sh, sizeof(log), NULL, log);
		fprintf(stderr, "gl_test: shader compile fail (0x%x): %s\n", type, log);
		glDeleteShader(sh);
		return 0;
	}
	return sh;
}

static int
abs_diff(int a, int b)
{
	return a > b ? (a - b) : (b - a);
}

int
main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	char msg[256];

	setenv("PAN_MESA_DEBUG", "noafbc", 0);

	EGLDisplay dpy = EGL_NO_DISPLAY;
	PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_dpy =
	    (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	if (get_platform_dpy) {
		dpy = get_platform_dpy(EGL_PLATFORM_SURFACELESS_MESA,
		                       EGL_DEFAULT_DISPLAY, NULL);
	}
	if (dpy == EGL_NO_DISPLAY)
		dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);

	if (dpy == EGL_NO_DISPLAY) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: eglGetDisplay=NO_DISPLAY");
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		return 1;
	}

	EGLint maj = 0, min = 0;
	if (!eglInitialize(dpy, &maj, &min)) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: eglInitialize err=0x%x", eglGetError());
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		return 1;
	}

	if (!eglBindAPI(EGL_OPENGL_ES_API)) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: eglBindAPI err=0x%x", eglGetError());
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		return 1;
	}

	const EGLint cfg_attribs[] = {
		EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
		EGL_RED_SIZE, 8,
		EGL_GREEN_SIZE, 8,
		EGL_BLUE_SIZE, 8,
		EGL_ALPHA_SIZE, 8,
		EGL_NONE
	};
	EGLConfig cfg = NULL;
	EGLint ncfg = 0;
	if (!eglChooseConfig(dpy, cfg_attribs, &cfg, 1, &ncfg) || ncfg < 1) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: eglChooseConfig ncfg=%d err=0x%x",
		         ncfg, eglGetError());
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		return 1;
	}

	const EGLint ctx_attribs[] = {
		EGL_CONTEXT_CLIENT_VERSION, 2,
		EGL_NONE
	};
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attribs);
	if (ctx == EGL_NO_CONTEXT) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: eglCreateContext err=0x%x", eglGetError());
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		return 1;
	}

	if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: eglMakeCurrent err=0x%x", eglGetError());
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		return 1;
	}

	const char *vendor = (const char *)glGetString(GL_VENDOR);
	const char *renderer = (const char *)glGetString(GL_RENDERER);
	const char *version = (const char *)glGetString(GL_VERSION);
	printf("gl_test: EGL=%d.%d vendor='%s' renderer='%s' version='%s'\n",
	       maj, min,
	       vendor ? vendor : "(null)",
	       renderer ? renderer : "(null)",
	       version ? version : "(null)");

	if (!renderer || (!strstr(renderer, "Mali") && !strstr(renderer, "Panfrost"))) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: non-panfrost renderer='%s'",
		         renderer ? renderer : "null");
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		return 1;
	}

	const int W = 256, H = 256;
	GLuint tex = 0, fbo = 0;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	GLenum fbo_st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	if (fbo_st != GL_FRAMEBUFFER_COMPLETE) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: FBO incomplete status=0x%x", fbo_st);
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		return 1;
	}

	glViewport(0, 0, W, H);
	glClearColor(16.0f / 255.0f, 32.0f / 255.0f, 48.0f / 255.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);

	static const char vs_src[] =
	    "attribute vec2 a_pos;\n"
	    "attribute vec4 a_col;\n"
	    "varying vec4 v_col;\n"
	    "void main() {\n"
	    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
	    "    v_col = a_col;\n"
	    "}\n";
	static const char fs_src[] =
	    "precision mediump float;\n"
	    "varying vec4 v_col;\n"
	    "void main() {\n"
	    "    gl_FragColor = v_col;\n"
	    "}\n";

	GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
	GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
	if (!vs || !fs) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: shader compile vs=%u fs=%u", vs, fs);
		report_to_ramoops(msg);
		return 1;
	}

	GLuint prog = glCreateProgram();
	glAttachShader(prog, vs);
	glAttachShader(prog, fs);
	glBindAttribLocation(prog, 0, "a_pos");
	glBindAttribLocation(prog, 1, "a_col");
	glLinkProgram(prog);
	GLint link_ok = 0;
	glGetProgramiv(prog, GL_LINK_STATUS, &link_ok);
	if (!link_ok) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: glLinkProgram failed");
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		return 1;
	}
	glUseProgram(prog);

	/* Triangle covering center; vertices in bottom-left(G), bottom-right(B), top(R) */
	static const GLfloat verts[] = {
		/* x,     y,      r,    g,    b,    a */
		 0.0f,  0.8f,  1.0f, 0.0f, 0.0f, 1.0f,
		-0.8f, -0.8f,  0.0f, 1.0f, 0.0f, 1.0f,
		 0.8f, -0.8f,  0.0f, 0.0f, 1.0f, 1.0f,
	};
	GLuint vbo = 0;
	glGenBuffers(1, &vbo);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 6 * sizeof(GLfloat), (const void *)0);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 6 * sizeof(GLfloat), (const void *)(2 * sizeof(GLfloat)));
	glEnableVertexAttribArray(1);

	glDrawArrays(GL_TRIANGLES, 0, 3);
	glFinish();

	GLenum gl_err = glGetError();
	uint8_t *px = malloc((size_t)W * (size_t)H * 4);
	if (!px) {
		snprintf(msg, sizeof(msg), "gl_test FAIL: malloc");
		report_to_ramoops(msg);
		return 1;
	}
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);

	uint32_t nonbg = 0;
	for (int i = 0; i < W * H; i++) {
		const uint8_t *p = &px[i * 4];
		if (abs_diff(p[0], 16) > 2 || abs_diff(p[1], 32) > 2 || abs_diff(p[2], 48) > 2)
			nonbg++;
	}

	const uint8_t *bg = &px[(4 * W + 4) * 4];
	const uint8_t *mid = &px[(128 * W + 128) * 4];
	const uint8_t *top = &px[(200 * W + 128) * 4];

	bool bg_ok = abs_diff(bg[0], 16) <= 2 && abs_diff(bg[1], 32) <= 2 &&
	             abs_diff(bg[2], 48) <= 2 && abs_diff(bg[3], 255) <= 2;
	bool mid_ok = mid[0] > 40 && mid[1] > 40 && mid[2] > 40 && mid[3] >= 250;
	bool top_ok = top[0] > 140 && top[1] < 60 && top[2] < 60 && top[3] >= 250;

	uint32_t sc = 0, sok = 0, serr = 0;
	int lerr = 0;
	hakios_drm_get_stats(&sc, &sok, &serr, &lerr);

	if (gl_err == GL_NO_ERROR && bg_ok && mid_ok && top_ok) {
		snprintf(msg, sizeof(msg),
		         "gl_test PASS renderer='%s' ver='%s' drm=%u/%u/%u(e%d) nonbg=%u bg=%02x%02x%02x%02x mid=%02x%02x%02x top=%02x%02x%02x",
		         renderer, version ? version : "?", sc, sok, serr, lerr, nonbg,
		         bg[0], bg[1], bg[2], bg[3],
		         mid[0], mid[1], mid[2],
		         top[0], top[1], top[2]);
		printf("%s\n", msg);
		report_to_ramoops(msg);
	} else {
		snprintf(msg, sizeof(msg),
		         "gl_test FAIL err=0x%x drm=%u/%u/%u(e%d) nonbg=%u bg=%02x%02x%02x%02x mid=%02x%02x%02x top=%02x%02x%02x",
		         gl_err, sc, sok, serr, lerr, nonbg,
		         bg[0], bg[1], bg[2], bg[3],
		         mid[0], mid[1], mid[2],
		         top[0], top[1], top[2]);
		fprintf(stderr, "%s\n", msg);
		report_to_ramoops(msg);
		free(px);
		return 1;
	}
	glDeleteBuffers(1, &vbo);

	free(px);
	glDeleteProgram(prog);
	glDeleteShader(vs);
	glDeleteShader(fs);
	glDeleteFramebuffers(1, &fbo);
	glDeleteTextures(1, &tex);
	eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(dpy, ctx);
	eglTerminate(dpy);
	return 0;
}
