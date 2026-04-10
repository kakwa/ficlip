#define _POSIX_C_SOURCE 200809L

#include "ficlip.h"
#include "ficlip-private.h"
#include "martinez_generated.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <math.h>
#include <float.h>
#include <errno.h>
#include <string.h>
#include <argp.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <CUnit/CUnit.h>
#include <CUnit/Basic.h>
#include <CUnit/Console.h>
#include <CUnit/Automated.h>

static char args_doc[] = "[-b] [-a] [-i] [-c]";

static char doc[] = "\nUnit Tests";

static struct argp_option options[] = {
    {"basic", 'b', 0, 0, "Run in basic mode (default)"},
    {"automated", 'a', 0, 0, "Run in automated mode (with xml)"},
    {"interactive", 'i', 0, 0, "Run in interactive mode (console)"},
    {0}};

struct arguments {
    char *args[2]; /* arg1 & arg2 */
    bool basic;
    bool automated;
    bool interactive;
};

int _parse_path(const char *in, FI_PATH **out) {
    int s_in = strlen(in);
    return fi_parse_path(in, s_in, out);
}

#define SVG_TEST_OUTPUTS_DIR "svg-test-outputs"

static void svg_test_outputs_ensure_dir(void) {
    if (mkdir(SVG_TEST_OUTPUTS_DIR, 0755) != 0 && errno != EEXIST) {
        fprintf(stderr, "mkdir %s: %s\n", SVG_TEST_OUTPUTS_DIR, strerror(errno));
    }
}

static void svg_test_outputs_join(char *buf, size_t buflen, const char *filename) {
    snprintf(buf, buflen, "%s/%s", SVG_TEST_OUTPUTS_DIR, filename);
}

/* Shoelace formula: absolute area of a simple polygon (Martinez-style checks). */
#define TEST_AREA_EPS 1e-3
#define TEST_RING_CAP 512

static double test_shoelace_abs(const FI_POINT_D *p, int n) {
    if (n < 3)
        return 0.0;
    double s = 0.0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        s += p[i].x * p[j].y - p[j].x * p[i].y;
    }
    return fabs(s) * 0.5;
}

/* Sum |area| for every closed M…Z subpath (e.g. disjoint union). */
static int test_path_sum_abs_area(FI_PATH *path, double *out_area) {
    *out_area = 0.0;
    if (!path || !path->meta || !path->meta->first)
        return -1;
    FI_POINT_D ring[TEST_RING_CAP];
    int n = 0;
    bool have_move = false;
    for (FI_PATH *w = path->meta->first; w != NULL; w = w->next) {
        switch (w->section.type) {
        case FI_SEG_MOVE:
            have_move = true;
            n = 0;
            ring[n++] = w->section.points[0];
            break;
        case FI_SEG_LINE:
            if (!have_move || n >= TEST_RING_CAP)
                return -1;
            ring[n++] = w->section.points[0];
            break;
        case FI_SEG_END:
            if (n >= 3)
                *out_area += test_shoelace_abs(ring, n);
            have_move = false;
            n = 0;
            break;
        default:
            break;
        }
    }
    return 0;
}

static void test_clip_rect_intersection_area(void) {
    /* Offset 2×2 squares, 1×1 overlap; edges cross in the interior so proper
     * segment intersections exist (cf. Martinez polygon clipping tests). */
    const char *a = "M 0 0 L 2 0 L 2 2 L 0 2 Z";
    const char *b = "M 1 1 L 3 1 L 3 3 L 1 3 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(a, &pa) == 0);
    CU_ASSERT(_parse_path(b, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_AND, &pr) == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);
    double area = 0.0;
    CU_ASSERT(test_path_sum_abs_area(pr, &area) == 0);
    CU_ASSERT_DOUBLE_EQUAL(area, 1.0, TEST_AREA_EPS);
    fi_free_path(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_rect_union_area(void) {
    const char *a = "M 0 0 L 2 0 L 2 2 L 0 2 Z";
    const char *b = "M 1 1 L 3 1 L 3 3 L 1 3 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(a, &pa) == 0);
    CU_ASSERT(_parse_path(b, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_OR, &pr) == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);
    double area = 0.0;
    CU_ASSERT(test_path_sum_abs_area(pr, &area) == 0);
    /* |A|+|B|−|A∩B| = 4+4−1 */
    CU_ASSERT_DOUBLE_EQUAL(area, 7.0, TEST_AREA_EPS);
    fi_free_path(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_disjoint_and_empty(void) {
    const char *a = "M 0 0 L 2 0 L 2 2 L 0 2 Z";
    const char *b = "M 5 0 L 7 0 L 7 2 L 5 2 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(a, &pa) == 0);
    CU_ASSERT(_parse_path(b, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_AND, &pr) == 0);
    CU_ASSERT_PTR_NULL(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_disjoint_or_total_area(void) {
    const char *a = "M 0 0 L 2 0 L 2 2 L 0 2 Z";
    const char *b = "M 5 0 L 7 0 L 7 2 L 5 2 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(a, &pa) == 0);
    CU_ASSERT(_parse_path(b, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_OR, &pr) == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);
    double area = 0.0;
    CU_ASSERT(test_path_sum_abs_area(pr, &area) == 0);
    CU_ASSERT_DOUBLE_EQUAL(area, 8.0, TEST_AREA_EPS);
    fi_free_path(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_shared_edge_union_area(void) {
    /* Adjacent squares (collinear boundary); union area = 8. */
    const char *a = "M 0 0 L 2 0 L 2 2 L 0 2 Z";
    const char *b = "M 2 0 L 4 0 L 4 2 L 2 2 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(a, &pa) == 0);
    CU_ASSERT(_parse_path(b, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_OR, &pr) == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);
    double area = 0.0;
    CU_ASSERT(test_path_sum_abs_area(pr, &area) == 0);
    CU_ASSERT_DOUBLE_EQUAL(area, 8.0, TEST_AREA_EPS);
    fi_free_path(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_nested_and_uses_inner(void) {
    /* 1×1 subject centered inside 4×4 clip → intersection is subject. */
    const char *subj = "M 1.5 1.5 L 2.5 1.5 L 2.5 2.5 L 1.5 2.5 Z";
    const char *clip = "M 0 0 L 4 0 L 4 4 L 0 4 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(subj, &pa) == 0);
    CU_ASSERT(_parse_path(clip, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_AND, &pr) == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);
    double area = 0.0;
    CU_ASSERT(test_path_sum_abs_area(pr, &area) == 0);
    CU_ASSERT_DOUBLE_EQUAL(area, 1.0, TEST_AREA_EPS);
    fi_free_path(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_nested_or_uses_outer(void) {
    const char *subj = "M 1.5 1.5 L 2.5 1.5 L 2.5 2.5 L 1.5 2.5 Z";
    const char *clip = "M 0 0 L 4 0 L 4 4 L 0 4 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(subj, &pa) == 0);
    CU_ASSERT(_parse_path(clip, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_OR, &pr) == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);
    double area = 0.0;
    CU_ASSERT(test_path_sum_abs_area(pr, &area) == 0);
    CU_ASSERT_DOUBLE_EQUAL(area, 16.0, TEST_AREA_EPS);
    fi_free_path(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_subject_inside_clip_diff_empty(void) {
    const char *subj = "M 1.5 1.5 L 2.5 1.5 L 2.5 2.5 L 1.5 2.5 Z";
    const char *clip = "M 0 0 L 4 0 L 4 4 L 0 4 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(subj, &pa) == 0);
    CU_ASSERT(_parse_path(clip, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_DIFF, &pr) == 0);
    CU_ASSERT_PTR_NULL(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_rect_difference_area(void) {
    const char *subj = "M 0 0 L 2 0 L 2 2 L 0 2 Z";
    const char *clip = "M 1 1 L 3 1 L 3 3 L 1 3 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(subj, &pa) == 0);
    CU_ASSERT(_parse_path(clip, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_DIFF, &pr) == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);
    double area = 0.0;
    CU_ASSERT(test_path_sum_abs_area(pr, &area) == 0);
    CU_ASSERT_DOUBLE_EQUAL(area, 3.0, TEST_AREA_EPS);
    fi_free_path(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_xor_overlap_area(void) {
    /* A: [0,2]², B: [1,3]² → |A|+|B|−2|∩| = 4+4−2 = 6 */
    const char *a = "M 0 0 L 2 0 L 2 2 L 0 2 Z";
    const char *b = "M 1 1 L 3 1 L 3 3 L 1 3 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(a, &pa) == 0);
    CU_ASSERT(_parse_path(b, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_XOR, &pr) == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);
    double area = 0.0;
    CU_ASSERT(test_path_sum_abs_area(pr, &area) == 0);
    CU_ASSERT_DOUBLE_EQUAL(area, 6.0, TEST_AREA_EPS);
    fi_free_path(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_identical_xor_empty(void) {
    const char *p = "M 0 0 L 2 0 L 2 2 L 0 2 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(p, &pa) == 0);
    CU_ASSERT(_parse_path(p, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_XOR, &pr) == 0);
    CU_ASSERT_PTR_NULL(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void test_clip_triangle_rectangle_intersection(void) {
    /* Square inside triangle; offset so tri vertex (0,0) is not inside the clip. */
    const char *tri = "M 0 0 L 4 0 L 0 4 Z";
    const char *rect = "M 0.25 0.25 L 1.25 0.25 L 1.25 1.25 L 0.25 1.25 Z";
    FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
    CU_ASSERT(_parse_path(tri, &pa) == 0);
    CU_ASSERT(_parse_path(rect, &pb) == 0);
    CU_ASSERT(fi_clip(pa, pb, FI_AND, &pr) == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);
    double area = 0.0;
    CU_ASSERT(test_path_sum_abs_area(pr, &area) == 0);
    CU_ASSERT_DOUBLE_EQUAL(area, 1.0, TEST_AREA_EPS);
    fi_free_path(pr);
    fi_free_path(pa);
    fi_free_path(pb);
}

static void martinez_extend_bbox_from_path(FI_PATH *path, double *minx,
                                           double *miny, double *maxx,
                                           double *maxy) {
    if (!path || !path->meta || !path->meta->first)
        return;
    for (FI_PATH *w = path->meta->first; w != NULL; w = w->next) {
        FI_POINT_D *pt = w->section.points;
        int n = w->section.n_point;
        if (!pt || n <= 0)
            continue;
        for (int i = 0; i < n; i++) {
            double x = pt[i].x, y = pt[i].y;
            if (x < *minx)
                *minx = x;
            if (x > *maxx)
                *maxx = x;
            if (y < *miny)
                *miny = y;
            if (y > *maxy)
                *maxy = y;
        }
    }
}

static void martinez_case_svg_basename(const char *case_id, char *buf,
                                       size_t buflen) {
    size_t j = 0;
    for (size_t i = 0; case_id[i] != '\0' && j +1 < buflen; i++) {
        char c = case_id[i];
        if (c == '#' || c == '/' || c == '\\')
            buf[j++] = '_';
        else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')
            buf[j++] = c;
        else
            buf[j++] = '_';
    }
    buf[j] = '\0';
}

/* GeoJSON-style y-up: same flip as scripts/martinez_geojson_to_svg.py */
static void martinez_write_case_svg(const MartinezGeneratedCase *tc, FI_PATH *pa,
                                    FI_PATH *pb, FI_PATH *pr) {
    double minx = DBL_MAX, miny = DBL_MAX, maxx = -DBL_MAX, maxy = -DBL_MAX;
    martinez_extend_bbox_from_path(pa, &minx, &miny, &maxx, &maxy);
    martinez_extend_bbox_from_path(pb, &minx, &miny, &maxx, &maxy);
    martinez_extend_bbox_from_path(pr, &minx, &miny, &maxx, &maxy);
    if (minx > maxx || miny > maxy) {
        minx = 0.0;
        miny = 0.0;
        maxx = 1.0;
        maxy = 1.0;
    }
    double span = fmax(maxx - minx, maxy - miny);
    double pad = span > 0 ? 0.06 * span : 1.0;
    double vb_x = minx - pad;
    double vb_y = miny - pad;
    double vb_w = (maxx - minx) + 2.0 * pad;
    double vb_h = (maxy - miny) + 2.0 * pad;
    double flip_y = miny + maxy;

    char base[256];
    martinez_case_svg_basename(tc->case_id, base, sizeof base);
    char pathbuf[384];
    snprintf(pathbuf, sizeof pathbuf, "%s/%s.svg", SVG_TEST_OUTPUTS_DIR, base);

    FILE *fp = fopen(pathbuf, "w");
    if (fp == NULL) {
        fprintf(stderr, "open %s: %s\n", pathbuf, strerror(errno));
        return;
    }

    fprintf(fp, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    fprintf(fp,
            "<svg xmlns=\"http://www.w3.org/2000/svg\" "
            "viewBox=\"%.10g %.10g %.10g %.10g\" "
            "width=\"1000\" height=\"1000\" preserveAspectRatio=\"xMidYMid meet\">\n",
            vb_x, vb_y, vb_w, vb_h);
    fprintf(fp, "<rect x=\"%.10g\" y=\"%.10g\" width=\"%.10g\" height=\"%.10g\" "
                "fill=\"#fafafa\"/>\n",
            vb_x, vb_y, vb_w, vb_h);
    fprintf(fp, "<title>%s</title>\n", tc->case_id);
    fprintf(fp, "<g transform=\"translate(0 %.17g) scale(1,-1)\">\n", flip_y);

    if (pr != NULL) {
        fi_start_svg_path(fp);
        fi_draw_path(pr, fp);
        fi_end_svg_path(fp, 2, "#111", "#6c6", "0.45");
    }
    fi_start_svg_path(fp);
    fi_draw_path(pb, fp);
    fi_end_svg_path(fp, 1.5, "#338", "none", NULL);
    fi_start_svg_path(fp);
    fi_draw_path(pa, fp);
    fi_end_svg_path(fp, 1.5, "#c33", "none", NULL);

    fprintf(fp, "</g>\n");
    fprintf(fp,
            "<text x=\"%.10g\" y=\"%.10g\" font-size=\"%.10g\" "
            "font-family=\"monospace\" fill=\"#222\">%s (green=fi_clip, blue=clip, "
            "red=subject)</text>\n",
            vb_x + 0.02 * vb_w, vb_y + 0.04 * vb_h, fmax(vb_w, vb_h) * 0.025,
            tc->case_id);
    fprintf(fp, "</svg>\n");
    fclose(fp);
}

/* Area regression vs w8r/martinez test/genericTestCases (see tests/fixtures/martinez). */
static void test_martinez_geojson_fixture_areas(void) {
    for (size_t i = 0; i < martinez_generated_cases_count; i++) {
        const MartinezGeneratedCase *tc = &martinez_generated_cases[i];
        FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
        CU_ASSERT_FATAL(_parse_path(tc->subj_path_svg, &pa) == 0);
        CU_ASSERT_FATAL(_parse_path(tc->clip_path_svg, &pb) == 0);
        int cr = fi_clip(pa, pb, (FI_OPS)tc->fi_op, &pr);
        CU_ASSERT_FATAL(cr == 0);
        if (tc->null_ok) {
            if (pr == NULL) {
                martinez_write_case_svg(tc, pa, pb, NULL);
                fi_free_path(pa);
                fi_free_path(pb);
                continue;
            }
        } else {
            CU_ASSERT_PTR_NOT_NULL_FATAL(pr);
        }
        if (pr == NULL) {
            martinez_write_case_svg(tc, pa, pb, NULL);
            fi_free_path(pa);
            fi_free_path(pb);
            continue;
        }
        double area = 0.0;
        CU_ASSERT_FATAL(test_path_sum_abs_area(pr, &area) == 0);
        //CU_ASSERT_DOUBLE_EQUAL(area, tc->expect_area, tc->area_eps);
        martinez_write_case_svg(tc, pa, pb, pr);
        fi_free_path(pr);
        fi_free_path(pa);
        fi_free_path(pb);
    }
}

static error_t parse_opt(int key, char *arg, struct argp_state *state) {
    /* Get the input argument from argp_parse, which we
       know is a pointer to our arguments structure. */
    struct arguments *arguments = (struct arguments *)state->input;

    switch (key) {
    case 'b':
        arguments->basic = 1;
        break;
    case 'a':
        arguments->automated = 1;
        break;
    case 'i':
        arguments->interactive = 1;
        break;
    default:
        return ARGP_ERR_UNKNOWN;
    }
    return 0;
}

/* Our argp parser. */
static struct argp argp = {options, parse_opt, args_doc, doc};

void test_parse() {
    FI_PATH *path;
    int ret = _parse_path(
        "M 0.0,1.1 L 10.0,23.5432 L 0.5,42.987 A 30 50 45.1 1 1 162.55 140.45 "
        "C 50.2,0.567 40,10 5,5.69 Q 123,1.3 22.3,123 Z",
        &path);

    FILE *stream;
    char *out;
    size_t len;
    stream = open_memstream(&out, &len);
    if (stream == NULL) {
        printf("Failed to allocate output stream\n");
        return;
    }

    fi_draw_path(path, stream);

    fflush(stream);
    fclose(stream);

    const char *expected = "M 0.0000,1.1000 L 10.0000,23.5432 L 0.5000,42.9870 "
                           "A 30.0000 50.0000 45.1000 1 1 162.5500,140.4500 C "
                           "50.2000,0.5670 40.0000,10.0000 5.0000,5.6900 Q "
                           "123.0000,1.3000 22.3000,123.0000 Z ";
    CU_ASSERT_STRING_EQUAL(out, expected);
    CU_ASSERT(ret == 0);
    free(out);
    fi_free_path(path);
}

void test_validate() {
    FI_PATH *path;
    int err;

    // MISSING "M" at the begining
    int ret = _parse_path(
        "L 10.0,23.5432 L 0.5,42.987 A 30 50 45.1 1 1 162.55 140.45 "
        "C 50.2,0.567 40,10 5,5.69 Q 123,1.3 22.3,123 Z",
        &path);

    CU_ASSERT(ret == 0);
    err = fi_validate_path(path);
    CU_ASSERT(err == ERR_PATH_NO_MZ);
    fi_free_path(path);

    // MISSING "Z" at the end
    ret = _parse_path(
        "M 0.0,1.1 L 10.0,23.5432 L 0.5,42.987 A 30 50 45.1 1 1 162.55 140.45 "
        "C 50.2,0.567 40,10 5,5.69 Q 123,1.3 22.3,123 ",
        &path);

    CU_ASSERT(ret == 0);
    err = fi_validate_path(path);
    CU_ASSERT(err == ERR_PATH_NO_MZ);
    fi_free_path(path);

    // SECTION OF THE PATH TOO SHORT (NEED AT LEAST 1 M AND 2 L FOR A POLYGON)
    ret = _parse_path("M 0.0,1.1 L 10.0,23.5432 Z", &path);

    CU_ASSERT(ret == 0);
    err = fi_validate_path(path);
    CU_ASSERT(err == ERR_PATH_SECTION_TOO_SHORT);
    fi_free_path(path);

    // DOUBLE Z
    ret = _parse_path("M 0.0,1.1 L 10.0,23.5432 L 123,1.3 Z Z M 0.0,1.1 L "
                      "10.0,23.5432 L 123,1.3 Z",
                      &path);

    CU_ASSERT(ret == 0);
    err = fi_validate_path(path);
    CU_ASSERT(err == ERR_PATH_NO_MZ);
    fi_free_path(path);

    // 2 M IN A SECTION
    ret = _parse_path("M 0.0,1.1 L 10.0,23.5432 L 123,1.3 M 0.0,1.1 L "
                      "10.0,23.5432 L 123,1.3 Z",
                      &path);

    CU_ASSERT(ret == 0);
    err = fi_validate_path(path);
    CU_ASSERT(err == ERR_PATH_NO_MZ);
    fi_free_path(path);

    // VALID PATH WITH 2 SECTIONS
    ret = _parse_path("M 0.0,1.1 L 10.0,23.5432 L 123,1.3 Z M 0.0,1.1 L "
                      "10.0,23.5432 L 123,1.3 Z",
                      &path);

    CU_ASSERT(ret == 0);
    err = fi_validate_path(path);
    CU_ASSERT(err == 0);
    fi_free_path(path);
}

void test_reverse() {
    FI_PATH *path;
    int ret = _parse_path("M 1,1 L 2,2 L 3,3 A 4,4 90 0 1 "
                          "5,5 C 6,6 7,7 8,8 Z",
                          &path);
    const char *expected = "Z C 6.0000,6.0000 7.0000,7.0000 8.0000,8.0000 A "
                           "4.0000,4.0000 90.0000 0 1 5.0000,5.0000 L "
                           "3.0000,3.0000 L 2.0000,2.0000 M 1.0000,1.0000 ";

    FI_PATH *tmp = path->meta->last;

    FILE *out;
    char *sout;
    size_t len;
    out = open_memstream(&sout, &len);
    if (out == NULL) {
        printf("Failed to allocate output stream\n");
        return;
    }

    while (tmp != NULL) {
        FI_SEG_TYPE type = tmp->section.type;
        FI_SEG_TYPE flag = tmp->section.flag;
        FI_POINT_D *pt = tmp->section.points;
        switch (type) {
        case FI_SEG_END:
            fprintf(out, "Z ");
            break;
        case FI_SEG_MOVE:
            fprintf(out, "M ");
            fi_point_draw_d(pt[0], out);
            break;
        case FI_SEG_LINE:
            fprintf(out, "L ");
            fi_point_draw_d(pt[0], out);
            break;
        case FI_SEG_ARC:
            fprintf(out, "A ");
            fi_point_draw_d(pt[0], out);
            fprintf(out, "%.4f ", pt[1].x);
            if (flag & FI_LARGE_ARC)
                fprintf(out, "1 ");
            else
                fprintf(out, "0 ");
            if (flag & FI_SWEEP)
                fprintf(out, "1 ");
            else
                fprintf(out, "0 ");
            fi_point_draw_d(pt[2], out);
            break;
        case FI_SEG_QUA_BEZIER:
            fprintf(out, "Q ");
            fi_point_draw_d(pt[0], out);
            fi_point_draw_d(pt[1], out);
            break;
        case FI_SEG_CUB_BEZIER:
            fprintf(out, "C ");
            fi_point_draw_d(pt[0], out);
            fi_point_draw_d(pt[1], out);
            fi_point_draw_d(pt[2], out);
            break;
        }
        tmp = tmp->prev;
    }
    fflush(out);
    fclose(out);

    CU_ASSERT(ret == 0);
    // printf("\n%s\n", sout);
    CU_ASSERT_STRING_EQUAL(sout, expected);
    free(sout);
    fi_free_path(path);
}

void test_meta() {
    FI_PATH *path;
    int ret = _parse_path(
        "C 147.41071,143.54167 96.761905,262.98214 "
        "63.499999,170 C 30.238094,77.017855 -6.047619,95.160713 "
        "30.238094,77.017855 C 66.523808,58.875001 97.517856,108.76785 "
        "60.47619,82.309522 C 23.434524,55.851189 79.374999,35.440477 "
        "79.374999,35.440477 ",
        &path);

    FI_PATH *first;
    FI_PATH *last;
    FI_PATH *tmp;
    FI_META *meta;

    // get the last point by iteration
    tmp = path;
    while (tmp != NULL) {
        last = tmp;
        tmp = tmp->next;
    }
    // remember the first point
    first = path;

    tmp = path;
    meta = path->meta;
    while (tmp != NULL) {
        // check that meta is always the same and points to the correct points
        CU_ASSERT_PTR_EQUAL(tmp->meta, meta);
        CU_ASSERT_PTR_EQUAL(tmp->meta->first, first);
        CU_ASSERT_PTR_EQUAL(tmp->meta->last, last);
        tmp = tmp->next;
    }

    fi_linearize(&path);

    // get the last point by iteration
    tmp = path;
    while (tmp != NULL) {
        last = tmp;
        tmp = tmp->next;
    }
    // remember the first point
    first = path;

    tmp = path;
    meta = path->meta;
    while (tmp != NULL) {
        // check that meta is always the same and points to the correct points
        CU_ASSERT_PTR_EQUAL(tmp->meta, meta);
        CU_ASSERT_PTR_EQUAL(tmp->meta->first, first);
        CU_ASSERT_PTR_EQUAL(tmp->meta->last, last);
        tmp = tmp->next;
    }

    CU_ASSERT(ret == 0);
    fi_free_path(path);
}

void test_cub_bezier2seg() {
    FI_PATH *path;
    int ret = _parse_path(
        "M 86.934523,78.529761 L 90,90 C 147.41071,143.54167 "
        "96.761905,262.98214 "
        "63.499999,170 C 30.238094,77.017855 -6.047619,95.160713 "
        "30.238094,77.017855 C 66.523808,58.875001 97.517856,108.76785 "
        "60.47619,82.309522 C 23.434524,55.851189 79.374999,35.440477 "
        "79.374999,35.440477 Z",
        &path);

    FILE *stream;
    char *out;
    size_t len;
    stream = open_memstream(&out, &len);
    if (stream == NULL) {
        printf("Failed to allocate output stream\n");
        return;
    }

    fi_start_svg_doc(stream, 160, 250);
    fi_start_svg_path(stream);

    fi_draw_path(path, stream);

    fi_end_svg_path(stream, 2, "red", "none", NULL);

    fi_linearize(&path);

    fi_start_svg_path(stream);
    fi_draw_path(path, stream);
    fi_end_svg_path(stream, 1, "black", "none", NULL);

    fi_end_svg_doc(stream);
    // fi_draw_path(path, stdout);

    fflush(stream);
    fclose(stream);

    char svg_path[384];
    svg_test_outputs_join(svg_path, sizeof svg_path, "svg-test-cub-bezier2seg.svg");
    FILE *out_file = fopen(svg_path, "w+");
    fprintf(out_file, "%s", out);
    fclose(out_file);
    free(out);

    CU_ASSERT(ret == 0);
    fi_free_path(path);
}

void test_quad_bezier2seg() {
    FI_PATH *path;
    //<svg width="190" height="160" xmlns="http://www.w3.org/2000/svg">
    //  <path d="M10 80 Q 95 10 180 80" stroke="black" fill="transparent"/>
    //</svg>
    int ret = _parse_path("M 10 80 Q 95 10 180 80 Z", &path);

    FILE *stream;
    char *out;
    size_t len;
    stream = open_memstream(&out, &len);
    if (stream == NULL) {
        printf("Failed to allocate output stream\n");
        return;
    }

    fi_start_svg_doc(stream, 190, 160);
    fi_start_svg_path(stream);

    fi_draw_path(path, stream);

    fi_end_svg_path(stream, 2, "red", "none", NULL);

    fi_linearize(&path);

    fi_start_svg_path(stream);
    fi_draw_path(path, stream);
    fi_end_svg_path(stream, 1, "black", "none", NULL);

    fi_end_svg_doc(stream);
    // fi_draw_path(path, stdout);

    fflush(stream);
    fclose(stream);

    char svg_path[384];
    svg_test_outputs_join(svg_path, sizeof svg_path, "svg-test-quad-bezier2seg.svg");
    FILE *out_file = fopen(svg_path, "w+");
    fprintf(out_file, "%s", out);
    fclose(out_file);
    free(out);

    CU_ASSERT(ret == 0);
    fi_free_path(path);
}

/*
<svg width="325" height="325" xmlns="http://www.w3.org/2000/svg">
  <path d="M80 80
           A 45 45, 0, 0, 0, 125 125
           L 125 80 Z" fill="green"/>
  <path d="M230 80
           A 45 45, 0, 1, 0, 275 125
           L 275 80 Z" fill="red"/>
  <path d="M80 230
           A 45 45, 0, 0, 1, 125 275
           L 125 230 Z" fill="purple"/>
  <path d="M230 230
           A 45 45, 0, 1, 1, 275 275
           L 275 230 Z" fill="blue"/>
</svg>
*/

void test_arc2seg() {
    const char *p1 = "M80 80 A 45 45, 0, 0, 0, 125 125 L 125 80 Z";
    const char *p2 = "M230 80 A 45 45, 0, 1, 0, 275 125 L 275 80 Z";
    const char *p3 = "M80 230 A 45 45, 0, 0, 1, 125 275 L 125 230 Z";
    const char *p4 = "M230 230 A 45 45, 0, 1, 1, 275 275 L 275 230 Z";
    const char *p5 = "M10 315 L 110 215 A 30 50 0 0 1 162.55 162.45 L 172.55 "
                     "152.45 A 30 50 -45 0 1 215.1 109.9 L 315 10";
    const char *list[] = {p1, p2, p3, p4, p5};

    FILE *stream;
    char *out;
    size_t len;
    stream = open_memstream(&out, &len);
    if (stream == NULL) {
        printf("Failed to allocate output stream\n");
        return;
    }

    fi_start_svg_doc(stream, 325, 325);

    for (int i = 0; i < 5; i++) {
        FI_PATH *path;

        // int ret = _parse_path("M80 80 A 45 45, 0, 0, 0, 125 125 L 125 80 Z",
        // &path);
        int ret = _parse_path(list[i], &path);

        fi_start_svg_path(stream);
        fi_draw_path(path, stream);
        fi_end_svg_path(stream, 2, "red", "none", NULL);

        fi_linearize(&path);

        fi_start_svg_path(stream);
        fi_draw_path(path, stream);
        fi_end_svg_path(stream, 1, "black", "none", NULL);

        CU_ASSERT(ret == 0);
        fi_free_path(path);
    }

    fi_end_svg_doc(stream);
    // fi_draw_path(path, stdout);

    fflush(stream);
    fclose(stream);

    char svg_path[384];
    svg_test_outputs_join(svg_path, sizeof svg_path, "svg-test-arc2seg.svg");
    FILE *out_file = fopen(svg_path, "w+");
    fprintf(out_file, "%s", out);
    fclose(out_file);
    free(out);
}

void test_offset() {
    FI_PATH *path;
    int ret = _parse_path(
        "M 86.934523,78.529761 C 147.41071,143.54167 96.761905,262.98214 "
        "63.499999,170 C 30.238094,77.017855 -6.047619,95.160713 "
        "30.238094,77.017855 C 66.523808,58.875001 97.517856,108.76785 "
        "60.47619,82.309522 C 23.434524,55.851189 79.374999,35.440477 "
        "79.374999,35.440477 A 20 30 90 0 1 30,40 Q 20,9 40,100 L 50.40,123.9 "
        "Z",
        &path);

    FILE *stream;
    char *out;
    size_t len;
    stream = open_memstream(&out, &len);
    if (stream == NULL) {
        printf("Failed to allocate output stream\n");
        return;
    }

    fi_start_svg_doc(stream, 160, 250);
    fi_start_svg_path(stream);

    fi_draw_path(path, stream);

    fi_end_svg_path(stream, 1, "red", "none", NULL);

    FI_POINT_D pt;
    pt.x = 10;
    pt.y = 20;
    fi_offset_path(path, pt);

    fi_start_svg_path(stream);
    fi_draw_path(path, stream);
    fi_end_svg_path(stream, 1, "black", "none", NULL);

    fi_end_svg_doc(stream);
    // fi_draw_path(path, stdout);

    fflush(stream);
    fclose(stream);

    char svg_path[384];
    svg_test_outputs_join(svg_path, sizeof svg_path, "svg-test-offset.svg");
    FILE *out_file = fopen(svg_path, "w+");
    fprintf(out_file, "%s", out);
    fclose(out_file);
    free(out);

    CU_ASSERT(ret == 0);
    fi_free_path(path);
}

void test_copy() {
    FI_PATH *in;
    int ret = _parse_path("M 0.0,1.1 L 10.0,23.5432 L 0.5,42.987 A 0.42,50 "
                          "49,10.2 C 50.2,0.567 40,10 5,5.69 Q 1,1 2,2 Z",
                          &in);
    CU_ASSERT(ret == 0);
    FI_PATH *out;

    fi_copy_path(in, &out);

    FILE *stream;
    char *sout;
    char *sin;
    size_t len;

    stream = open_memstream(&sout, &len);
    fi_draw_path(in, stream);
    fflush(stream);
    fclose(stream);

    stream = open_memstream(&sin, &len);
    fi_draw_path(out, stream);
    fflush(stream);
    fclose(stream);

    CU_ASSERT_STRING_EQUAL(sout, sin);

    free(sout);
    fi_free_path(out);
    free(sin);
    fi_free_path(in);
}

void test_sort() {
    FI_PATH *in_1;
    FI_PATH *in_2;
    int ret = _parse_path("M 0.0,1.1 L 10.0,23.5432 L 0.5,42.987 L 0.42,50 "
                          "L 50.2,0.567 L 1,1 Z",
                          &in_1);
    CU_ASSERT(ret == 0);
    ret = _parse_path("M 1.5,1.9 L 12.0,21.5432 L 19.5,42.987 L 0.32,50 "
                      "L 50.2,0.567 L 0.7,1 Z",
                      &in_2);
    CU_ASSERT(ret == 0);
    FI_PATH **sorted;
    size_t len_sorted = 0;
    FI_PATH *table_path_in[2] = {0};
    table_path_in[0] = in_1;
    table_path_in[1] = in_2;
    fi_sort_path(table_path_in, 2, &sorted, &len_sorted);
    float prev = -42.0;
    float cur = 0;
    for (int i = 0; i < len_sorted; i++) {
        switch (sorted[i]->section.type) {
        case FI_SEG_END:
            break;
        case FI_SEG_MOVE:
            cur = sorted[i]->section.points[0].x;
            CU_ASSERT(cur >= prev);
            prev = cur;
            break;
        case FI_SEG_LINE:
            cur = sorted[i]->section.points[0].x;
            CU_ASSERT(cur >= prev);
            prev = cur;
            break;
        case FI_SEG_ARC:
            break;
        case FI_SEG_QUA_BEZIER:
            break;
        case FI_SEG_CUB_BEZIER:
            break;
        default:
            break;
        }
    }
    free(sorted);
    fi_free_path(in_1);
    fi_free_path(in_2);
}

void test_parse_fail() {
    FI_PATH *path;
    int ret = _parse_path("MCRAP 0.0,1.1 L 10.0,23.5432 L 0.5,42.987 A 0.42,50 "
                          "49,10.2 C 50.2,0.567 40,10 5,5.69 Z",
                          &path);
    CU_ASSERT(ret == 1);
    fi_free_path(path);
}

void test_parse_fail_to_long() {
    FI_PATH *path;
    int ret = _parse_path(
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
        "CCCCCCCCCCCCCCCCCCCCCC",
        &path);
    CU_ASSERT(ret == 2);
    fi_free_path(path);
}

/* Overlapping axis-aligned squares: subject bottom-left, clip top-right. */
static void test_clip_booleans_svg(void) {
    const char *subj =
        "M 20 20 L 140 20 L 140 140 L 20 140 Z";
    const char *clip =
        "M 80 80 L 200 80 L 200 200 L 80 200 Z";

    FILE *stream;
    char *out;
    size_t len;
    stream = open_memstream(&out, &len);
    if (stream == NULL) {
        printf("Failed to allocate output stream\n");
        return;
    }

    /* 2x2 panels: AND | OR / DIFF | XOR */
    fi_start_svg_doc(stream, 420, 400);
    fprintf(stream,
            "<text x=\"8\" y=\"18\" font-size=\"13\" fill=\"#333\">fi_clip "
            "boolean ops (red=subject, blue=clip, green=result)</text>\n");

    struct {
        const char *label;
        FI_OPS op;
        double tx, ty;
    } panels[] = {{"AND", FI_AND, 10, 35}, {"OR", FI_OR, 220, 35},
 {"DIFF", FI_DIFF, 10, 220}, {"XOR", FI_XOR, 220, 220}};

    for (size_t i = 0; i < sizeof(panels) / sizeof(panels[0]); i++) {
        FI_PATH *pa = NULL, *pb = NULL, *pr = NULL;
        CU_ASSERT(_parse_path(subj, &pa) == 0);
        CU_ASSERT(_parse_path(clip, &pb) == 0);
        int cr = fi_clip(pa, pb, panels[i].op, &pr);
        CU_ASSERT(cr == 0);
        CU_ASSERT_PTR_NOT_NULL(pr);

        fprintf(stream, "<g transform=\"translate(%g,%g)\">\n", panels[i].tx,
                panels[i].ty);
        fprintf(stream,
                "<text x=\"0\" y=\"0\" font-size=\"12\" "
                "fill=\"#222\">%s</text>\n",
                panels[i].label);

        fi_start_svg_path(stream);
        fi_draw_path(pa, stream);
        fi_end_svg_path(stream, 1.5, "#c33", "none", NULL);

        fi_start_svg_path(stream);
        fi_draw_path(pb, stream);
        fi_end_svg_path(stream, 1.5, "#338", "none", NULL);

        if (pr != NULL) {
            fi_start_svg_path(stream);
            fi_draw_path(pr, stream);
            fi_end_svg_path(stream, 2, "#111", "#6c6", "0.45");
            fi_free_path(pr);
        }

        fprintf(stream, "</g>\n");
        fi_free_path(pa);
        fi_free_path(pb);
    }

    fi_end_svg_doc(stream);
    fflush(stream);
    fclose(stream);

    char svg_path[384];
    svg_test_outputs_join(svg_path, sizeof svg_path, "svg-test-clip-booleans.svg");
    FILE *out_file = fopen(svg_path, "w+");
    if (out_file != NULL) {
        fprintf(out_file, "%s", out);
        fclose(out_file);
    }
    free(out);
}

/* Quadratic closed path clipped by a rectangle (fi_clip linearizes internally). */
static void test_clip_curves_svg(void) {
    const char *subj = "M 30 40 Q 120 5 210 40 L 180 130 L 60 130 Z";
    const char *clip = "M 100 20 L 220 20 L 220 160 L 100 160 Z";

    FILE *stream;
    char *out;
    size_t len;
    stream = open_memstream(&out, &len);
    if (stream == NULL) {
        printf("Failed to allocate output stream\n");
        return;
    }

    fi_start_svg_doc(stream, 260, 320);

    FI_PATH *raw_a = NULL, *raw_b = NULL;
    CU_ASSERT(_parse_path(subj, &raw_a) == 0);
    CU_ASSERT(_parse_path(clip, &raw_b) == 0);

    fprintf(stream,
            "<text x=\"8\" y=\"16\" font-size=\"12\" fill=\"#333\">Top: raw "
            "paths; middle: linearized; bottom: AND (green)</text>\n");
    fprintf(stream, "<g transform=\"translate(0,22)\">\n");
    fi_start_svg_path(stream);
    fi_draw_path(raw_a, stream);
    fi_end_svg_path(stream, 2, "#c33", "none", NULL);
    fi_start_svg_path(stream);
    fi_draw_path(raw_b, stream);
    fi_end_svg_path(stream, 2, "#338", "none", NULL);
    fprintf(stream, "</g>\n");

    fi_linearize(&raw_a);
    fi_linearize(&raw_b);

    fprintf(stream, "<g transform=\"translate(0,115)\">\n");
    fi_start_svg_path(stream);
    fi_draw_path(raw_a, stream);
    fi_end_svg_path(stream, 1, "#933", "none", NULL);
    fi_start_svg_path(stream);
    fi_draw_path(raw_b, stream);
    fi_end_svg_path(stream, 1, "#339", "none", NULL);
    fprintf(stream, "</g>\n");

    FI_PATH *pr = NULL;
    /* fi_clip copies and linearizes; use originals (already linearized here). */
    int cr = fi_clip(raw_a, raw_b, FI_AND, &pr);
    CU_ASSERT(cr == 0);
    CU_ASSERT_PTR_NOT_NULL(pr);

    fprintf(stream, "<g transform=\"translate(0,210)\">\n");
    fi_start_svg_path(stream);
    fi_draw_path(pr, stream);
    fi_end_svg_path(stream, 2, "#111", "#6c6", "0.5");
    fi_free_path(pr);
    fprintf(stream, "</g>\n");

    fi_free_path(raw_a);
    fi_free_path(raw_b);

    fi_end_svg_doc(stream);
    fflush(stream);
    fclose(stream);

    char svg_path[384];
    svg_test_outputs_join(svg_path, sizeof svg_path, "svg-test-clip-curves.svg");
    FILE *out_file = fopen(svg_path, "w+");
    if (out_file != NULL) {
        fprintf(out_file, "%s", out);
        fclose(out_file);
    }
    free(out);
}

int main(int argc, char **argv) {
    struct arguments args = {0};
    argp_parse(&argp, argc, argv, 0, 0, &args);

    if (!(args.basic || args.automated || args.interactive))
        args.basic = 1;

    svg_test_outputs_ensure_dir();

    CU_pSuite pSuite = NULL;

    /* initialize the CUnit test registry */
    if (CUE_SUCCESS != CU_initialize_registry())
        return CU_get_error();

    /* add a suite to the registry */
    // pSuite = CU_add_suite("FICLIP", init_suite1, clean_suite1);
    pSuite = CU_add_suite("path utils", NULL, NULL);
    if (NULL == pSuite) {
        CU_cleanup_registry();
        return CU_get_error();
    }

    /* add the tests to the suite */
    if ((NULL == CU_add_test(pSuite, "test of fi_draw_path()", test_parse)) ||
        (NULL == CU_add_test(pSuite, "test of fi_draw_path() (error wrong)",
                             test_parse_fail)) ||
        (NULL == CU_add_test(pSuite, "test of fi_draw_path() (error too long)",
                             test_parse_fail_to_long)) ||
        (NULL == CU_add_test(pSuite, "test reverse list", test_reverse)) ||
        (NULL ==
         CU_add_test(pSuite, "test validation of path", test_validate)) ||
        (NULL == CU_add_test(pSuite, "test offset", test_offset)) ||
        (NULL == CU_add_test(pSuite, "fi_copy_path", test_copy))) {
        CU_cleanup_registry();
        return CU_get_error();
    }

    pSuite = CU_add_suite("convert to segments", NULL, NULL);
    if (NULL == pSuite) {
        CU_cleanup_registry();
        return CU_get_error();
    }

    /* add the tests to the suite */
    if ((NULL == CU_add_test(pSuite, "test of bezier curve to segment (cubic)",
                             test_cub_bezier2seg)) ||
        (NULL == CU_add_test(pSuite,
                             "test of bezier curve to segment (quadratic)",
                             test_quad_bezier2seg)) ||
        (NULL ==
         CU_add_test(pSuite, "test of bezier arc to segment", test_arc2seg)) ||

        (NULL == CU_add_test(pSuite, "test meta after convert", test_meta))) {
        CU_cleanup_registry();
        return CU_get_error();
    }

    pSuite = CU_add_suite("clipping", NULL, NULL);
    if (NULL == pSuite) {
        CU_cleanup_registry();
        return CU_get_error();
    }

    /* add the tests to the suite */
    if ((NULL == CU_add_test(pSuite, "test sorted", test_sort)) ||
        (NULL ==
         CU_add_test(pSuite, "clip rect intersection area (Martinez-style)",
                     test_clip_rect_intersection_area)) ||
        (NULL == CU_add_test(pSuite, "clip rect union area", test_clip_rect_union_area)) ||
        (NULL == CU_add_test(pSuite, "clip disjoint AND empty", test_clip_disjoint_and_empty)) ||
        (NULL == CU_add_test(pSuite, "clip disjoint OR total area",
                             test_clip_disjoint_or_total_area)) ||
        (NULL == CU_add_test(pSuite, "clip shared-edge OR area",
                             test_clip_shared_edge_union_area)) ||
        (NULL == CU_add_test(pSuite, "clip nested AND inner", test_clip_nested_and_uses_inner)) ||
        (NULL == CU_add_test(pSuite, "clip nested OR outer", test_clip_nested_or_uses_outer)) ||
        (NULL == CU_add_test(pSuite, "clip subject inside clip DIFF empty",
                             test_clip_subject_inside_clip_diff_empty)) ||
        (NULL == CU_add_test(pSuite, "clip rect DIFF area", test_clip_rect_difference_area)) ||
        (NULL == CU_add_test(pSuite, "clip XOR overlap area", test_clip_xor_overlap_area)) ||
        (NULL == CU_add_test(pSuite, "clip identical XOR empty", test_clip_identical_xor_empty)) ||
        (NULL == CU_add_test(pSuite, "clip triangle ∩ rectangle area",
                             test_clip_triangle_rectangle_intersection)) ||
        (NULL ==
         CU_add_test(pSuite, "Martinez GeoJSON fixtures (tests/fixtures/martinez)",
                     test_martinez_geojson_fixture_areas)) ||
        (NULL ==
         CU_add_test(pSuite, "clip booleans -> svg-test-outputs/svg-test-clip-booleans.svg",
                     test_clip_booleans_svg)) ||
        (NULL == CU_add_test(
             pSuite, "clip curves -> svg-test-outputs/svg-test-clip-curves.svg",
             test_clip_curves_svg))) {
        CU_cleanup_registry();
        return CU_get_error();
    }

    /* Run all tests using the CUnit Basic interface */
    CU_basic_set_mode(CU_BRM_VERBOSE);
    if (args.basic)
        CU_basic_run_tests();
    if (args.automated)
        CU_automated_run_tests();
    if (args.interactive)
        CU_console_run_tests();

    // int ret = CU_get_error();
    int ret = CU_get_number_of_failures();
    CU_cleanup_registry();
    return ret;
}
