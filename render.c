#include "shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_MAX_DIMENSIONS 4096
#include "stb_image.h"

#define INSTANCE_FLOATS 28
#define ATLAS_SIZE 1048

static const char *vertex_shader_src =
    "#version 300 es\n"
    "layout(location = 0) in vec2 a_unit;\n"
    "layout(location = 1) in vec4 i_rect;\n"
    "layout(location = 2) in vec4 i_color;\n"
    "layout(location = 3) in vec4 i_params;\n"
    "layout(location = 4) in vec4 i_border;\n"
    "layout(location = 5) in vec4 i_uv;\n"
    "layout(location = 6) in vec4 i_extra;\n"
    "layout(location = 7) in vec4 i_flags;\n"
    "uniform vec2 u_resolution;\n"
    "out vec2 v_unit;\n"
    "out vec4 v_rect;\n"
    "out vec4 v_color;\n"
    "out vec4 v_params;\n"
    "out vec4 v_border;\n"
    "out vec4 v_uv;\n"
    "out vec4 v_extra;\n"
    "out vec4 v_flags;\n"
    "void main() {\n"
    "    vec2 p = mix(i_rect.xy, i_rect.zw, a_unit);\n"
    "    vec2 c = (p / u_resolution) * 2.0 - 1.0;\n"
    "    gl_Position = vec4(c.x, -c.y, 0.0, 1.0);\n"
    "    v_unit = a_unit;\n"
    "    v_rect = i_rect;\n"
    "    v_color = i_color;\n"
    "    v_params = i_params;\n"
    "    v_border = i_border;\n"
    "    v_uv = i_uv;\n"
    "    v_extra = i_extra;\n"
    "    v_flags = i_flags;\n"
    "}\n";

static const char *fragment_shader_src =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_unit;\n"
    "in vec4 v_rect;\n"
    "in vec4 v_color;\n"
    "in vec4 v_params;\n"
    "in vec4 v_border;\n"
    "in vec4 v_uv;\n"
    "in vec4 v_extra;\n"
    "in vec4 v_flags;\n"
    "uniform sampler2D u_tex;\n"
    "out vec4 o_color;\n"
    "float sd_roundbox(vec2 p, vec2 b, float r) {\n"
    "    vec2 q = abs(p) - b + r;\n"
    "    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;\n"
    "}\n"
    "float sd_mixed_rect(vec2 p, vec2 b, float rt, float rb) {\n"
    "    float m = min(b.x, b.y);\n"
    "    float at = min(abs(rt), m);\n"
    "    float ab = min(abs(rb), m);\n"
    "    float top = p.y < 0.0 ? 1.0 : 0.0;\n"
    "    float r = mix(rb, rt, top);\n"
    "    float a = mix(ab, at, top);\n"
    "    vec2 pa = abs(p);\n"
    "    vec2 q = pa - b;\n"
    "    if (r >= 0.0) {\n"
    "        vec2 qq = q + r;\n"
    "        return min(max(qq.x, qq.y), 0.0) + length(max(qq, 0.0)) - r;\n"
    "    }\n"
    "    vec2 c = vec2(b.x - a, b.y - a);\n"
    "    float circ = a - length(pa - c);\n"
    "    return max(max(q.x, q.y), circ);\n"
    "}\n"
    "float sd_ellipse(vec2 p, vec2 r) {\n"
    "    float k = length(p / r);\n"
    "    return (k - 1.0) * min(r.x, r.y);\n"
    "}\n"
    "float sd_triangle(vec2 p, vec2 a, vec2 b, vec2 c) {\n"
    "    vec2 e0 = b - a;\n"
    "    vec2 e1 = c - b;\n"
    "    vec2 e2 = a - c;\n"
    "    vec2 v0 = p - a;\n"
    "    vec2 v1 = p - b;\n"
    "    vec2 v2 = p - c;\n"
    "    vec2 pq0 = v0 - e0 * clamp(dot(v0, e0) / dot(e0, e0), 0.0, 1.0);\n"
    "    vec2 pq1 = v1 - e1 * clamp(dot(v1, e1) / dot(e1, e1), 0.0, 1.0);\n"
    "    vec2 pq2 = v2 - e2 * clamp(dot(v2, e2) / dot(e2, e2), 0.0, 1.0);\n"
    "    float s = sign(e0.x * e2.y - e0.y * e2.x);\n"
    "    vec2 d0 = vec2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x));\n"
    "    vec2 d1 = vec2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x));\n"
    "    vec2 d2 = vec2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x));\n"
    "    vec2 d = min(min(d0, d1), d2);\n"
    "    return -sqrt(d.x) * sign(d.y);\n"
    "}\n"
    "void main() {\n"
    "    int shape = int(v_params.y + 0.5);\n"
    "    float ca = clamp(v_extra.x, 0.0, 1.0);\n"
    "    vec2 size = v_rect.zw - v_rect.xy;\n"
    "    vec2 hsize = size * 0.5;\n"
    "    vec2 pc = v_unit * size - hsize;\n"
    "    float r = min(v_params.x, min(hsize.x, hsize.y));\n"
    "    float d = 0.0;\n"
    "    float w = 0.0;\n"
    "    float cov = 0.0;\n"
    "    float bw = v_params.z;\n"
    "    vec4 col = vec4(0.0);\n"
    "    if (shape == 4) {\n"
    "        vec2 uv = mix(v_uv.xy, v_uv.zw, v_unit);\n"
    "        d = sd_mixed_rect(pc, hsize, v_extra.z, v_extra.w);\n"
    "        w = fwidth(d);\n"
    "        cov = 1.0 - smoothstep(-w, w, d);\n"
    "        vec4 tex = texture(u_tex, uv);\n"
    "        if (bw > 0.0) {\n"
    "            float cov_in = 1.0 - smoothstep(-w, w, d + bw);\n"
    "            float band = cov - cov_in;\n"
    "            if (v_flags.x > 0.5 && pc.y < -hsize.y + bw) {\n"
    "                band = 0.0;\n"
    "            }\n"
    "            col = tex * cov_in + v_border * band;\n"
    "        } else {\n"
    "            col = tex * cov;\n"
    "        }\n"
    "        o_color = col * ca;\n"
    "        return;\n"
    "    }\n"
    "    if (shape == 5) {\n"
    "        vec2 uv = mix(v_uv.xy, v_uv.zw, v_unit);\n"
    "        col = v_color * texture(u_tex, uv).r;\n"
    "        o_color = col * ca;\n"
    "        return;\n"
    "    }\n"
    "    if (shape == 1) {\n"
    "        d = sd_ellipse(pc, max(hsize, vec2(0.001)));\n"
    "    } else if (shape == 3) {\n"
    "        vec2 p = v_unit * size;\n"
    "        d = sd_triangle(p, vec2(hsize.x, 0.0), vec2(0.0, size.y), vec2(size.x, size.y));\n"
    "    } else if (shape == 6) {\n"
    "        d = sd_mixed_rect(pc, hsize, v_extra.z, v_extra.w);\n"
    "    } else {\n"
    "        d = sd_mixed_rect(pc, hsize, v_extra.z, v_extra.w);\n"
    "    }\n"
    "    w = fwidth(d);\n"
    "    cov = 1.0 - smoothstep(-w, w, d);\n"
    "    if (shape == 6) {\n"
    "        float fr = clamp(v_extra.y, 0.0, 1.0);\n"
    "        vec4 base = v_border;\n"
    "        if (v_unit.x <= fr) {\n"
    "            base = v_color;\n"
    "        }\n"
    "        col = base * cov;\n"
    "        if (bw > 0.0) {\n"
    "            float cov_in = 1.0 - smoothstep(-w, w, d + bw);\n"
    "            float band = cov - cov_in;\n"
    "            if (v_flags.x > 0.5 && pc.y < -hsize.y + bw) {\n"
    "                band = 0.0;\n"
    "            }\n"
    "            col = mix(col, v_border, band);\n"
    "        }\n"
    "    } else if (bw > 0.0) {\n"
    "        float cov_in = 1.0 - smoothstep(-w, w, d + bw);\n"
    "        float band = cov - cov_in;\n"
    "        if (v_flags.x > 0.5 && pc.y < -hsize.y + bw) {\n"
    "            band = 0.0;\n"
    "        }\n"
    "        col = v_color * (cov - band) + v_border * band;\n"
    "    } else {\n"
    "        col = v_color * cov;\n"
    "    }\n"
    "    o_color = col * ca;\n"
    "}\n";

static GLuint compile_shader(GLenum type, const char *source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);

    GLint success;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        char log[512];
        glGetShaderInfoLog(shader, 512, NULL, log);
        fprintf(stderr, "vult-overlay: shader: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }

    return shader;
}

static void premultiply(uint8_t *px, int count) {
    for (int i = 0; i < count; i++) {
        uint32_t a = px[i * 4 + 3];
        px[i * 4 + 0] = (uint8_t)((px[i * 4 + 0] * a) / 255);
        px[i * 4 + 1] = (uint8_t)((px[i * 4 + 1] * a) / 255);
        px[i * 4 + 2] = (uint8_t)((px[i * 4 + 2] * a) / 255);
    }
}

static void copy_str(char *dst, const char *src, size_t size) {
    if (size == 0) {
        return;
    }

    if (!src) {
        dst[0] = '\0';
        return;
    }

    size_t n = strlen(src);

    if (n >= size) {
        n = size - 1;
    }

    memcpy(dst, src, n);
    dst[n] = '\0';
}

int texture_acquire(struct shell *shell, const char *path) {
    if (!path || !path[0]) {
        return -1;
    }

    for (int i = 0; i < MAX_TEXTURES; i++) {
        struct texture *t = &shell->textures[i];
        if (t->refs > 0 && strcmp(t->path, path) == 0) {
            t->refs++;
            return i;
        }
    }

    int slot = -1;
    for (int i = 0; i < MAX_TEXTURES; i++) {
        if (shell->textures[i].refs == 0) {
            slot = i;
            break;
        }
    }

    if (slot < 0) {
        return -1;
    }

    struct texture *t = &shell->textures[slot];

    if (t->id) {
        eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, shell->egl_context);
        glDeleteTextures(1, &t->id);
        eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }

    int w, h, comp;
    uint8_t *data = stbi_load(path, &w, &h, &comp, 4);
    if (!data) {
        fprintf(stderr, "vult-overlay: image load failed: %s\n", path);
        return -1;
    }

    if (w <= 0 || h <= 0) {
        stbi_image_free(data);
        return -1;
    }

    premultiply(data, w * h);

    eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, shell->egl_context);

    GLuint id;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenerateMipmap(GL_TEXTURE_2D);

    if (shell->debug) {
        fprintf(stderr, "art %s %dx%d\n", path, w, h);
    }

    eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

    stbi_image_free(data);

    t->id = id;
    t->w = w;
    t->h = h;
    t->refs = 1;
    copy_str(t->path, path, IMAGE_LEN);

    if (slot >= shell->texture_count) {
        shell->texture_count = slot + 1;
    }

    return slot;
}

void texture_release(struct shell *shell, int idx) {
    if (idx < 0 || idx >= MAX_TEXTURES) {
        return;
    }

    struct texture *t = &shell->textures[idx];
    if (t->refs <= 0) {
        return;
    }

    t->refs--;

    if (t->refs == 0) {
        if (t->id) {
            eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, shell->egl_context);
            glDeleteTextures(1, &t->id);
            eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }

        t->id = 0;
        t->w = 0;
        t->h = 0;
        t->path[0] = '\0';
    }
}

void texture_clear(struct shell *shell) {
    eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, shell->egl_context);

    for (int i = 0; i < MAX_TEXTURES; i++) {
        struct texture *t = &shell->textures[i];
        if (t->id) {
            glDeleteTextures(1, &t->id);
        }
        t->id = 0;
        t->w = 0;
        t->h = 0;
        t->refs = 0;
        t->path[0] = '\0';
    }

    shell->texture_count = 0;

    eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

static struct face_entry *face_get(struct shell *shell, const char *family, int32_t size) {
    const char *fam = (family && family[0]) ? family : "monospace";

    for (int i = 0; i < shell->face_count; i++) {
        if (shell->faces[i].size == size && strcmp(shell->faces[i].family, fam) == 0) {
            return &shell->faces[i];
        }
    }

    if (shell->face_count >= MAX_FACES) {
        return NULL;
    }

    FcPattern *pat = FcPatternCreate();
    FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)fam);
    FcConfigSubstitute(FcConfigGetCurrent(), pat, FcMatchPattern);
    FcDefaultSubstitute(pat);

    FcResult res;
    FcPattern *match = FcFontMatch(FcConfigGetCurrent(), pat, &res);
    if (!match) {
        FcPatternDestroy(pat);
        return NULL;
    }

    FcChar8 *file = NULL;
    int idx = 0;
    FcPatternGetString(match, FC_FILE, 0, &file);
    FcPatternGetInteger(match, FC_INDEX, 0, &idx);

    FT_Face face = NULL;
    if (file && FT_New_Face(shell->ft, (const char *)file, idx, &face) != 0) {
        face = NULL;
    }

    FcPatternDestroy(match);
    FcPatternDestroy(pat);

    if (!face) {
        return NULL;
    }

    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)size);

    struct face_entry *fe = &shell->faces[shell->face_count++];
    strncpy(fe->family, fam, FONT_LEN - 1);
    fe->family[FONT_LEN - 1] = '\0';
    fe->size = size;
    fe->face = face;

    return fe;
}

static int cp_fallback_slot(struct shell *shell, uint32_t cp, int32_t size) {
    uint32_t h = (cp * 2654435761u + (uint32_t)size * 40503u) % 2048;

    for (int probe = 0; probe < 2048; probe++) {
        struct cp_fb *e = &shell->cp_fb[h];
        if (!e->used) {
            break;
        }
        if (e->cp == cp && e->size == size) {
            return e->slot;
        }
        h = (h + 1) % 2048;
    }

    int slot = -1;

    FcPattern *pat = FcPatternCreate();
    FcCharSet *cs = FcCharSetCreate();
    FcCharSetAddChar(cs, cp);
    FcPatternAddCharSet(pat, FC_CHARSET, cs);
    FcCharSetDestroy(cs);
    FcConfigSubstitute(FcConfigGetCurrent(), pat, FcMatchPattern);
    FcDefaultSubstitute(pat);

    FcResult res;
    FcFontSet *sorted = FcFontSort(FcConfigGetCurrent(), pat, FcTrue, NULL, &res);

    if (sorted) {
        for (int i = 0; i < sorted->nfont && slot < 0; i++) {
            FcCharSet *covered = NULL;
            if (FcPatternGetCharSet(sorted->fonts[i], FC_CHARSET, 0, &covered) != FcResultMatch) {
                continue;
            }
            if (!FcCharSetHasChar(covered, cp)) {
                continue;
            }
            FcChar8 *family = NULL;
            if (FcPatternGetString(sorted->fonts[i], FC_FAMILY, 0, &family) != FcResultMatch) {
                continue;
            }
            struct face_entry *fe = face_get(shell, (const char *)family, size);
            if (fe && FT_Get_Char_Index(fe->face, cp) != 0) {
                slot = (int)(fe - shell->faces);
            }
        }
        FcFontSetDestroy(sorted);
    }

    FcPatternDestroy(pat);

    h = (cp * 2654435761u + (uint32_t)size * 40503u) % 2048;
    for (int probe = 0; probe < 2048; probe++) {
        if (!shell->cp_fb[h].used) {
            shell->cp_fb[h].used = 1;
            shell->cp_fb[h].cp = cp;
            shell->cp_fb[h].size = size;
            shell->cp_fb[h].slot = slot;
            break;
        }
        h = (h + 1) % 2048;
    }

    return slot;
}

static void atlas_reset(struct shell *shell) {
    glBindTexture(GL_TEXTURE_2D, shell->atlas_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, ATLAS_SIZE, ATLAS_SIZE, 0, GL_RED, GL_UNSIGNED_BYTE, NULL);
    shell->atlas_x = 0;
    shell->atlas_y = 0;
    shell->atlas_row = 0;
    memset(shell->glyph_cache, 0, sizeof(shell->glyph_cache));
}

static struct glyph_entry *glyph_get(struct shell *shell, struct face_entry *fe, int slot, uint32_t cp) {
    uint32_t hash = (cp * 2654435761u + (uint32_t)slot * 40503u) % GLYPH_CACHE;

    for (int probe = 0; probe < GLYPH_CACHE; probe++) {
        struct glyph_entry *g = &shell->glyph_cache[hash];
        if (g->used && g->face_slot == slot && g->cp == cp) {
            return g;
        }
        if (!g->used) {
            break;
        }
        hash = (hash + 1) % GLYPH_CACHE;
    }

    if (FT_Get_Char_Index(fe->face, cp) == 0) {
        int fb = cp_fallback_slot(shell, cp, fe->size);
        if (fb >= 0 && fb != slot && fb < shell->face_count) {
            return glyph_get(shell, &shell->faces[fb], fb, cp);
        }
    }

    if (FT_Load_Char(fe->face, cp, FT_LOAD_RENDER) != 0) {
        return NULL;
    }

    FT_GlyphSlot gs = fe->face->glyph;
    int32_t dw = (int32_t)gs->bitmap.width;
    int32_t dh = (int32_t)gs->bitmap.rows;

   	if (dw + 2 > ATLAS_SIZE || dh + 2 > ATLAS_SIZE) {
		struct glyph_entry *g = &shell->glyph_cache[hash];
		g->used = 1;
		g->face_slot = slot;
		g->cp = cp;
		g->u0 = 0.0f;
		g->v0 = 0.0f;
		g->u1 = 0.0f;
		g->v1 = 0.0f;
		g->w = 0;
		g->h = 0;
		g->bx = 0;
		g->by = 0;
		g->adv = (int32_t)(gs->advance.x >> 6);
		g->color = 0;
		return g;
	}
	if (shell->atlas_x + dw + 2 > ATLAS_SIZE) {
		shell->atlas_x = 0;
		shell->atlas_y += shell->atlas_row + 2;
		shell->atlas_row = 0;
	}
	if (shell->atlas_y + dh + 2 > ATLAS_SIZE) {
		atlas_reset(shell);
		hash = (cp * 2654435761u + (uint32_t)slot * 40503u) % GLYPH_CACHE;
		for (int probe = 0; probe < GLYPH_CACHE; probe++) {
			struct glyph_entry *g = &shell->glyph_cache[hash];
			if (g->used && g->face_slot == slot && g->cp == cp) {
				return g;
			}
			if (!g->used) {
				break;
			}
			hash = (hash + 1) % GLYPH_CACHE;
		}
	}

    if (dw > 0 && dh > 0) {
        glBindTexture(GL_TEXTURE_2D, shell->atlas_tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, gs->bitmap.pitch);
        glTexSubImage2D(GL_TEXTURE_2D, 0, shell->atlas_x, shell->atlas_y, dw, dh,
                        GL_RED, GL_UNSIGNED_BYTE, gs->bitmap.buffer);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }

    struct glyph_entry *g = &shell->glyph_cache[hash];
    g->used = 1;
    g->face_slot = slot;
    g->cp = cp;
    g->u0 = (float)shell->atlas_x / ATLAS_SIZE;
    g->v0 = (float)shell->atlas_y / ATLAS_SIZE;
    g->u1 = (float)(shell->atlas_x + dw) / ATLAS_SIZE;
    g->v1 = (float)(shell->atlas_y + dh) / ATLAS_SIZE;
    g->w = dw;
    g->h = dh;
    g->bx = (int32_t)gs->bitmap_left;
    g->by = (int32_t)gs->bitmap_top;
    g->adv = (int32_t)(gs->advance.x >> 6);
    g->color = 0;

    shell->atlas_x += dw + 2;
    if (dh > shell->atlas_row) {
        shell->atlas_row = dh;
    }

    return g;
}

static size_t utf8_decode(const char *s, size_t i, size_t len, uint32_t *cp) {
    unsigned char c = (unsigned char)s[i];

    if (c < 0x80) {
        *cp = c;
        return i + 1;
    }

    uint32_t code = 0;
    int extra = 0;

    if ((c & 0xe0) == 0xc0) {
        code = c & 0x1f;
        extra = 1;
    } else if ((c & 0xf0) == 0xe0) {
        code = c & 0x0f;
        extra = 2;
    } else if ((c & 0xf8) == 0xf0) {
        code = c & 0x07;
        extra = 3;
    } else {
        *cp = 0xfffd;
        return i + 1;
    }

    for (int k = 1; k <= extra && i + (size_t)k < len; k++) {
        unsigned char cc = (unsigned char)s[i + (size_t)k];
        if ((cc & 0xc0) != 0x80) {
            *cp = 0xfffd;
            return i + 1;
        }
        code = (code << 6) | (cc & 0x3f);
    }

    *cp = code;
    return i + (size_t)extra + 1;
}

int32_t render_measure_text(struct shell *shell, const char *font, int32_t size_px,
                            const char *text, int32_t *asc, int32_t *desc) {
    struct face_entry *fe = face_get(shell, font, size_px);
    if (!fe) {
        return 0;
    }

    FT_Size_Metrics *m = &fe->face->size->metrics;
    if (asc) {
        *asc = (int32_t)(m->ascender >> 6);
    }
    if (desc) {
        *desc = (int32_t)(m->descender >> 6);
    }

    int32_t total = 0;
    size_t pos = 0;
    size_t len = strlen(text);

    while (pos < len) {
        uint32_t cp;
        pos = utf8_decode(text, pos, len, &cp);

        struct face_entry *cur = fe;
        FT_UInt gi = FT_Get_Char_Index(cur->face, cp);
        if (gi == 0) {
            int fb = cp_fallback_slot(shell, cp, size_px);
            if (fb >= 0 && fb < shell->face_count) {
                cur = &shell->faces[fb];
                gi = FT_Get_Char_Index(cur->face, cp);
            }
        }
        if (gi == 0) {
            continue;
        }
        if (FT_Load_Glyph(cur->face, gi, FT_LOAD_DEFAULT) != 0) {
            continue;
        }
        total += (int32_t)(cur->face->glyph->advance.x >> 6);
    }

    return total;
}

static void set_instance_attribs(GLintptr offset) {
    GLsizei stride = INSTANCE_FLOATS * (GLsizei)sizeof(float);

    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, (void *)(offset));
    glEnableVertexAttribArray(1);
    glVertexAttribDivisor(1, 1);

    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, (void *)(offset + 4 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribDivisor(2, 1);

    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, (void *)(offset + 8 * sizeof(float)));
    glEnableVertexAttribArray(3);
    glVertexAttribDivisor(3, 1);

    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride, (void *)(offset + 12 * sizeof(float)));
    glEnableVertexAttribArray(4);
    glVertexAttribDivisor(4, 1);

    glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, stride, (void *)(offset + 16 * sizeof(float)));
    glEnableVertexAttribArray(5);
    glVertexAttribDivisor(5, 1);

    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, stride, (void *)(offset + 20 * sizeof(float)));
    glEnableVertexAttribArray(6);
    glVertexAttribDivisor(6, 1);

    glVertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, stride, (void *)(offset + 24 * sizeof(float)));
    glEnableVertexAttribArray(7);
    glVertexAttribDivisor(7, 1);
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) {
        return lo;
    }

    if (v > hi) {
        return hi;
    }

    return v;
}

static void pack_color(uint32_t c, float *out) {
    float a = (c & 0xff) / 255.0f;
    out[0] = ((c >> 24) & 0xff) / 255.0f * a;
    out[1] = ((c >> 16) & 0xff) / 255.0f * a;
    out[2] = ((c >> 8) & 0xff) / 255.0f * a;
    out[3] = a;
}

static float linear_to_srgb(float c) {
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

static void pack_floats(const float *c, float *out) {
    float a = c[3];
    out[0] = linear_to_srgb(c[0]) * a;
    out[1] = linear_to_srgb(c[1]) * a;
    out[2] = linear_to_srgb(c[2]) * a;
    out[3] = a;
}

static int draw_pass(struct output *output, EGLSurface surf, int lw, int lh,
                     double scale, int want_reserve) {
    struct shell *shell = output->shell;

    if (lw <= 0 || lh <= 0) {
        if (want_reserve) {
            output->reserve_dirty = false;
        } else {
            output->dirty = false;
        }
        return 0;
    }

    int pw = (int)(lw * scale + 0.5);
    int ph = (int)(lh * scale + 0.5);
    if (pw < 1 || ph < 1) {
        if (want_reserve) {
            output->reserve_dirty = false;
        } else {
            output->dirty = false;
        }
        return 0;
    }

    float s = (float)scale;

    eglMakeCurrent(shell->egl_display, surf, surf, shell->egl_context);

    glViewport(0, 0, pw, ph);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    static float inst[MAX_INSTANCES * INSTANCE_FLOATS];
    static int groups[MAX_INSTANCES];
    int icount = 0;

    for (int i = 0; i < output->node_count && icount < MAX_INSTANCES; i++) {
        struct node *n = &output->nodes[i];

        if (n->reserve != want_reserve) {
            continue;
        }

        if (!n->visible) {
            n->eff_alpha = 0.0f;
            continue;
        }

        float node_alpha = clampf(n->geom_anim.cur[ANIM_OPACITY], 0.0f, 1.0f);
        float fade = clampf(n->fade_anim.cur[ANIM_FADE], 0.0f, 1.0f);

        if (node_alpha <= 0.001f || fade <= 0.001f) {
            n->eff_alpha = 0.0f;
            continue;
        }

        float parent_alpha = 1.0f;

        if (n->parent >= 0 && n->parent < i &&
            output->nodes[n->parent].reserve == n->reserve) {
            parent_alpha = output->nodes[n->parent].eff_alpha;
        }

        float eff_alpha = clampf(node_alpha * parent_alpha * fade, 0.0f, 1.0f);
        n->eff_alpha = eff_alpha;

        if (eff_alpha <= 0.001f) {
            continue;
        }

        const float *cur = n->style_anim.cur;

        if (n->shape == SHAPE_TEXT) {
            if (n->rh <= 0 || n->text[0] == '\0') {
                continue;
            }

            struct face_entry *fe = face_get(shell, n->font, (int32_t)(n->font_size * s + 0.5f));
            if (!fe) {
                continue;
            }

            int slot = (int)(fe - shell->faces);
            uint32_t cps[TEXT_LEN];
            int ccount = 0;
            size_t pos = 0;
            size_t tlen = strlen(n->text);

            while (pos < tlen && ccount < TEXT_LEN) {
                pos = utf8_decode(n->text, pos, tlen, &cps[ccount++]);
            }

            float left = (float)n->rx * s;
            float right = (float)(n->rx + n->rw) * s;
            float top = (float)n->ry * s;
            float bottom = (float)(n->ry + n->rh) * s;
            float pen_x = (float)(n->tx * s);
            float baseline = (float)((n->ty + n->asc) * s);

            for (int k = 0; k < ccount && icount < MAX_INSTANCES; k++) {
                struct glyph_entry *g = glyph_get(shell, fe, slot, cps[k]);
                if (!g) {
                    continue;
                }

                if (g->w > 0 && g->h > 0) {
                    float x0 = pen_x + (float)g->bx;
                    float x1 = x0 + (float)g->w;
                    float y0 = baseline - (float)g->by;
                    float y1 = y0 + (float)g->h;

                    if (x1 > left && x0 < right && y1 > top && y0 < bottom) {
                        float cx0 = x0 > left ? x0 : left;
                        float cx1 = x1 < right ? x1 : right;
                        float cy0 = y0 > top ? y0 : top;
                        float cy1 = y1 < bottom ? y1 : bottom;

                        if (cx1 > cx0 && cy1 > cy0) {
                            float tx0 = (cx0 - x0) / (float)g->w;
                            float tx1 = (cx1 - x0) / (float)g->w;
                            float ty0 = (cy0 - y0) / (float)g->h;
                            float ty1 = (cy1 - y0) / (float)g->h;

                            float *f = &inst[icount * INSTANCE_FLOATS];
                            f[0] = cx0;
                            f[1] = cy0;
                            f[2] = cx1;
                            f[3] = cy1;
                            pack_floats(cur, &f[4]);
                            f[8] = 0.0f;
                            f[9] = (float)SHAPE_TEXT;
                            f[10] = 0.0f;
                            f[11] = 0.0f;
                            pack_color(0, &f[12]);
                            f[16] = g->u0 + (g->u1 - g->u0) * tx0;
                            f[17] = g->v0 + (g->v1 - g->v0) * ty0;
                            f[18] = g->u0 + (g->u1 - g->u0) * tx1;
                            f[19] = g->v0 + (g->v1 - g->v0) * ty1;
                            f[20] = eff_alpha;
                            f[21] = 0.0f;
                            f[22] = 0.0f;
                            f[23] = 0.0f;
                            f[24] = 0.0f;
                            f[25] = 0.0f;
                            f[26] = 0.0f;
                            f[27] = 0.0f;
                            groups[icount] = 1;
                            icount++;
                        }
                    }
                }

                pen_x += (float)g->adv;
            }

            continue;
        }

        if (n->shape == SHAPE_IMAGE && n->tex < 0) {
            continue;
        }

        if (n->rw <= 0 || n->rh <= 0) {
            continue;
        }

        float fraction = clampf(n->frac_anim.cur[ANIM_FRACTION], 0.0f, 1.0f);

        float *f = &inst[icount * INSTANCE_FLOATS];

        f[0] = (float)n->rx * s;
        f[1] = (float)n->ry * s;
        f[2] = (float)(n->rx + n->rw) * s;
        f[3] = (float)(n->ry + n->rh) * s;
        pack_floats(cur, &f[4]);
        f[8] = cur[8];
        f[9] = (float)n->shape;
        f[10] = cur[9];
        f[11] = 0.0f;
        pack_floats(&cur[4], &f[12]);
        if (n->shape == SHAPE_IMAGE && n->tex >= 0 && n->tex < shell->texture_count) {
            struct texture *t = &shell->textures[n->tex];
            float tw = (float)t->w;
            float th = (float)t->h;
            float nw = (float)n->rw;
            float nh = (float)n->rh;

            if (tw > 0.0f && th > 0.0f && nw > 0.0f && nh > 0.0f) {
                float sc = nw / tw;
                float scy = nh / th;
                if (scy > sc) {
                    sc = scy;
                }
                float cw = tw * sc;
                float ch = th * sc;
                float ox = (cw - nw) * 0.5f / cw;
                float oy = (ch - nh) * 0.5f / ch;
                f[16] = ox;
                f[17] = oy;
                f[18] = 1.0f - ox;
                f[19] = 1.0f - oy;
            } else {
                f[16] = 0.0f;
                f[17] = 0.0f;
                f[18] = 1.0f;
                f[19] = 1.0f;
            }
        } else {
            f[16] = 0.0f;
            f[17] = 0.0f;
            f[18] = 1.0f;
            f[19] = 1.0f;
        }

        f[20] = eff_alpha;
        f[21] = fraction;
        f[22] = (float)n->radius_top;
        f[23] = (float)n->radius_bottom;
        f[24] = n->no_top_border ? 1.0f : 0.0f;
        f[25] = 0.0f;
        f[26] = 0.0f;
        f[27] = 0.0f;

        if (n->shape == SHAPE_IMAGE && n->tex >= 0 && n->tex < shell->texture_count) {
            groups[icount] = 2 + n->tex;
        } else {
            groups[icount] = 0;
        }
        icount++;
    }

    if (!want_reserve && shell->tooltip.visible && shell->tooltip.output == output) {
        struct tooltip *tt = &shell->tooltip;
        struct tooltip_spec *td = &shell->tooltip_def;

        if (tt->width > 0 && tt->height > 0 && icount < MAX_INSTANCES) {
            float *f = &inst[icount * INSTANCE_FLOATS];
            f[0] = (float)tt->x * s;
            f[1] = (float)tt->y * s;
            f[2] = (float)(tt->x + tt->width) * s;
            f[3] = (float)(tt->y + tt->height) * s;
            pack_color(td->background, &f[4]);
            f[8] = (float)td->radius;
            f[9] = (float)SHAPE_RECT;
            f[10] = (float)td->border;
            f[11] = 0.0f;
            pack_color(td->border_color, &f[12]);
            f[16] = 0.0f;
            f[17] = 0.0f;
            f[18] = 1.0f;
            f[19] = 1.0f;
            f[20] = 1.0f;
            f[21] = 0.0f;
            f[22] = 0.0f;
            f[23] = 0.0f;
            f[24] = 0.0f;
            f[25] = 0.0f;
            f[26] = 0.0f;
            f[27] = 0.0f;
            groups[icount] = 0;
            icount++;
        }

        int32_t size_px = (int32_t)(td->size * s + 0.5f);
        if (size_px < 1) {
            size_px = 1;
        }

        struct face_entry *fe = face_get(shell, td->font, size_px);

        if (fe && tt->text[0]) {
            int slot = (int)(fe - shell->faces);
            uint32_t cps[TEXT_LEN];
            int ccount = 0;
            size_t pos = 0;
            size_t tlen = strlen(tt->text);

            while (pos < tlen && ccount < TEXT_LEN) {
                pos = utf8_decode(tt->text, pos, tlen, &cps[ccount++]);
            }

            float left = (float)tt->x * s;
            float right = (float)(tt->x + tt->width) * s;
            float top = (float)tt->y * s;
            float bottom = (float)(tt->y + tt->height) * s;
            float pen_x = (float)((tt->x + td->padding) * s);
            float baseline = (float)((tt->y + td->padding + tt->asc) * s);

            for (int k = 0; k < ccount && icount < MAX_INSTANCES; k++) {
                struct glyph_entry *g = glyph_get(shell, fe, slot, cps[k]);
                if (!g) {
                    continue;
                }

                if (g->w > 0 && g->h > 0) {
                    float x0 = pen_x + (float)g->bx;
                    float x1 = x0 + (float)g->w;
                    float y0 = baseline - (float)g->by;
                    float y1 = y0 + (float)g->h;

                    if (x1 > left && x0 < right && y1 > top && y0 < bottom) {
                        float cx0 = x0 > left ? x0 : left;
                        float cx1 = x1 < right ? x1 : right;
                        float cy0 = y0 > top ? y0 : top;
                        float cy1 = y1 < bottom ? y1 : bottom;

                        if (cx1 > cx0 && cy1 > cy0) {
                            float tx0 = (cx0 - x0) / (float)g->w;
                            float tx1 = (cx1 - x0) / (float)g->w;
                            float ty0 = (cy0 - y0) / (float)g->h;
                            float ty1 = (cy1 - y0) / (float)g->h;

                            float *f = &inst[icount * INSTANCE_FLOATS];
                            f[0] = cx0;
                            f[1] = cy0;
                            f[2] = cx1;
                            f[3] = cy1;
                            pack_color(td->color, &f[4]);
                            f[8] = 0.0f;
                            f[9] = (float)SHAPE_TEXT;
                            f[10] = 0.0f;
                            f[11] = 0.0f;
                            pack_color(0, &f[12]);
                            f[16] = g->u0 + (g->u1 - g->u0) * tx0;
                            f[17] = g->v0 + (g->v1 - g->v0) * ty0;
                            f[18] = g->u0 + (g->u1 - g->u0) * tx1;
                            f[19] = g->v0 + (g->v1 - g->v0) * ty1;
                            f[20] = 1.0f;
                            f[21] = 0.0f;
                            f[22] = 0.0f;
                            f[23] = 0.0f;
                            f[24] = 0.0f;
                            f[25] = 0.0f;
                            f[26] = 0.0f;
                            f[27] = 0.0f;
                            groups[icount] = 1;
                            icount++;
                        }
                    }
                }

                pen_x += (float)g->adv;
            }
        }
    }

    if (icount > 0) {
        glUseProgram(shell->shader_program);

        glUniform2f(shell->u_resolution_loc, (float)pw, (float)ph);
        glUniform1i(shell->u_tex_loc, 0);

        glBindBuffer(GL_ARRAY_BUFFER, shell->quad_vbo);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
        glEnableVertexAttribArray(0);
        glVertexAttribDivisor(0, 0);

        glBindBuffer(GL_ARRAY_BUFFER, shell->instance_vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(icount * INSTANCE_FLOATS * sizeof(float)), inst, GL_DYNAMIC_DRAW);

        glActiveTexture(GL_TEXTURE0);

        int run_start = 0;
        int run_group = groups[0];

        for (int k = 1; k <= icount; k++) {
            if (k < icount && groups[k] == run_group) {
                continue;
            }

            GLuint tex = shell->dummy_tex;
            if (run_group == 1) {
                tex = shell->atlas_tex;
            } else if (run_group >= 2 && run_group - 2 < shell->texture_count) {
                tex = shell->textures[run_group - 2].id;
            }

            glBindTexture(GL_TEXTURE_2D, tex);
            set_instance_attribs((GLintptr)(run_start * INSTANCE_FLOATS * sizeof(float)));
            glDrawArraysInstanced(GL_TRIANGLES, 0, 6, k - run_start);

            if (k < icount) {
                run_start = k;
                run_group = groups[k];
            }
        }
    }

    struct wl_surface *ws = want_reserve ? output->reserve_surface : output->surface;
    wl_surface_damage_buffer(ws, 0, 0, INT32_MAX, INT32_MAX);
    eglSwapBuffers(shell->egl_display, surf);
    eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

    if (want_reserve) {
        output->reserve_dirty = false;
    } else {
        output->dirty = false;
    }

    return 0;
}

void render_frame(struct output *output) {
    if (output->configured && output->egl_surface != EGL_NO_SURFACE && output->dirty) {
        draw_pass(output, output->egl_surface, output->width, output->height,
                  output->fscale > 0.0 ? output->fscale : 1.0, 0);
    }

    if (output->reserve_configured && output->reserve_egl_surface != EGL_NO_SURFACE && output->reserve_dirty) {
        int sc = output->scale > 0 ? output->scale : 1;
        draw_pass(output, output->reserve_egl_surface, output->reserve_width, output->reserve_height,
                  (double)sc, 1);
    }
}

int render_init(struct shell *shell) {
    shell->egl_display = eglGetDisplay((EGLNativeDisplayType)shell->display);
    if (shell->egl_display == EGL_NO_DISPLAY) {
        return -1;
    }

    EGLint major, minor;
    if (!eglInitialize(shell->egl_display, &major, &minor)) {
        return -1;
    }

    eglBindAPI(EGL_OPENGL_ES_API);

    EGLint config_attribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_NONE
    };

    EGLint num_configs;
    if (!eglChooseConfig(shell->egl_display, config_attribs, &shell->egl_config, 1, &num_configs) || num_configs == 0) {
        return -1;
    }

    EGLint context_attribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 3,
        EGL_NONE
    };

    shell->egl_context = eglCreateContext(shell->egl_display, shell->egl_config, EGL_NO_CONTEXT, context_attribs);
    if (shell->egl_context == EGL_NO_CONTEXT) {
        return -1;
    }

    eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, shell->egl_context);

    GLuint vs = compile_shader(GL_VERTEX_SHADER, vertex_shader_src);
    if (!vs) {
        return -1;
    }

    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fragment_shader_src);
    if (!fs) {
        glDeleteShader(vs);
        return -1;
    }

    shell->shader_program = glCreateProgram();
    glAttachShader(shell->shader_program, vs);
    glAttachShader(shell->shader_program, fs);
    glLinkProgram(shell->shader_program);

    GLint linked;
    glGetProgramiv(shell->shader_program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[512];
        glGetProgramInfoLog(shell->shader_program, 512, NULL, log);
        fprintf(stderr, "vult-overlay: link: %s\n", log);
        glDeleteProgram(shell->shader_program);
        shell->shader_program = 0;
        glDeleteShader(vs);
        glDeleteShader(fs);
        return -1;
    }

    glDeleteShader(vs);
    glDeleteShader(fs);

    shell->u_resolution_loc = glGetUniformLocation(shell->shader_program, "u_resolution");
    shell->u_tex_loc = glGetUniformLocation(shell->shader_program, "u_tex");

    static const float quad[12] = {
        0.0f, 0.0f,
        1.0f, 0.0f,
        1.0f, 1.0f,
        0.0f, 0.0f,
        1.0f, 1.0f,
        0.0f, 1.0f
    };

    glGenBuffers(1, &shell->quad_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, shell->quad_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);

    glGenBuffers(1, &shell->instance_vbo);

    uint8_t white[4] = { 255, 255, 255, 255 };
    glGenTextures(1, &shell->dummy_tex);
    glBindTexture(GL_TEXTURE_2D, shell->dummy_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glGenTextures(1, &shell->atlas_tex);
    glBindTexture(GL_TEXTURE_2D, shell->atlas_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, ATLAS_SIZE, ATLAS_SIZE, 0, GL_RED, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    eglSwapInterval(shell->egl_display, 1);

    eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

    if (FT_Init_FreeType(&shell->ft) != 0) {
        return -1;
    }

    FcInit();

    return 0;
}

void render_cleanup(struct shell *shell) {
    for (int i = 0; i < shell->face_count; i++) {
        FT_Done_Face(shell->faces[i].face);
    }
    shell->face_count = 0;

    if (shell->ft) {
        FT_Done_FreeType(shell->ft);
        shell->ft = NULL;
    }

    EGLSurface current_surface = EGL_NO_SURFACE;

    for (int i = 0; i < shell->output_count; i++) {
        if (shell->outputs[i].egl_surface != EGL_NO_SURFACE) {
            current_surface = shell->outputs[i].egl_surface;
            break;
        }
    }

    if (current_surface != EGL_NO_SURFACE &&
        shell->egl_display != EGL_NO_DISPLAY &&
        shell->egl_context != EGL_NO_CONTEXT) {
        if (eglMakeCurrent(shell->egl_display, current_surface, current_surface, shell->egl_context)) {
            texture_clear(shell);
            if (shell->atlas_tex) {
                glDeleteTextures(1, &shell->atlas_tex);
                shell->atlas_tex = 0;
            }
            if (shell->dummy_tex) {
                glDeleteTextures(1, &shell->dummy_tex);
                shell->dummy_tex = 0;
            }
            if (shell->quad_vbo) {
                glDeleteBuffers(1, &shell->quad_vbo);
                shell->quad_vbo = 0;
            }
            if (shell->instance_vbo) {
                glDeleteBuffers(1, &shell->instance_vbo);
                shell->instance_vbo = 0;
            }
            if (shell->shader_program) {
                glDeleteProgram(shell->shader_program);
                shell->shader_program = 0;
            }
            eglMakeCurrent(shell->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }
    }

    if (shell->egl_context != EGL_NO_CONTEXT) {
        eglDestroyContext(shell->egl_display, shell->egl_context);
        shell->egl_context = EGL_NO_CONTEXT;
    }
    if (shell->egl_display != EGL_NO_DISPLAY) {
        eglTerminate(shell->egl_display);
        shell->egl_display = EGL_NO_DISPLAY;
    }
}
