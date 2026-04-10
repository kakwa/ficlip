/* This file is part of the ficlip clipping library
 *
 * ficlip is licensed under MIT.
 *
 * Copyright 2017, Pierre-Francois Carpentier
 *
 * Boolean clipping follows the Martinez–Rueda view of segments and fill:
 * `fi_insert_events` / `fi_sort_events` build a Bentley–Ottmann-style event
 * order (F. Martínez, A. J. Rueda, F. R. Feito; see also sean.fun polygon
 * clipping pt.2). `fi_clip` subdivides edges at all crossings and traces
 * results using Greiner–Hormann–style contour walking (simple polygons, first
 * subpath of each path). A full status-stack BO implementation can consume
 * the same event queue later.
 */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>
#include "ficlip.h"
#include "ficlip-private.h"

#define FI_EPS 1e-9

/* -------------------------------------------------------------------------- */
/* Martinez–Rueda event ordering (see Martinez, Rueda, Feito; sean.fun pt.2) */
/* -------------------------------------------------------------------------- */

static int fi_points_compare(FI_POINT_D p1, FI_POINT_D p2) {
    if (fabs(p1.x - p2.x) > FI_EPS)
        return (p1.x < p2.x) ? -1 : 1;
    if (fabs(p1.y - p2.y) > FI_EPS)
        return (p1.y < p2.y) ? -1 : 1;
    return 0;
}

/* Cross (B - A) x (P - A); >= 0 means P is on or to the left of directed AB. */
static bool fi_point_above_or_on_seg(FI_POINT_D p, FI_POINT_D a, FI_POINT_D b) {
    if (fabs(b.x - a.x) <= FI_EPS) {
        double ymin = fmin(a.y, b.y);
        return p.y + FI_EPS >= ymin;
    }
    double cross = (p.y - a.y) * (b.x - a.x) - (b.y - a.y) * (p.x - a.x);
    return cross >= -FI_EPS;
}

/* eventCompare: returns <0 if a before b, >0 if after, 0 if equivalent. */
static int fi_event_compare(FI_SWEEPEVENT *a, FI_SWEEPEVENT *b) {
    if (!a || !b || !a->other || !b->other)
        return 0;
    int c = fi_points_compare(a->point, b->point);
    if (c != 0)
        return c;
    FI_POINT_D ao = a->other->point;
    FI_POINT_D bo = b->other->point;
    c = fi_points_compare(ao, bo);
    if (c != 0)
        return c;
    /* Same segment (degenerate queue): treat as equal. */
    if (a->other == b || b->other == a)
        return 0;
    if (a->is_left_event != b->is_left_event)
        return a->is_left_event ? 1 : -1; /* end (right) before start (left) */
    bool a_above = fi_point_above_or_on_seg(ao, b->point, bo);
    return a_above ? 1 : -1;
}

typedef struct {
    FI_SWEEPEVENT **buf;
    size_t n;
    size_t cap;
} fi_event_array;

static int fi_event_array_push(fi_event_array *a, FI_SWEEPEVENT *e) {
    if (a->n >= a->cap) {
        size_t nc = a->cap ? a->cap * 2 : 64;
        FI_SWEEPEVENT **nb = realloc(a->buf, nc * sizeof(*nb));
        if (!nb)
            return -1;
        a->buf = nb;
        a->cap = nc;
    }
    a->buf[a->n++] = e;
    return 0;
}

static int fi_event_cmp_qsort(const void *va, const void *vb) {
    FI_SWEEPEVENT *a = *(FI_SWEEPEVENT *const *)va;
    FI_SWEEPEVENT *b = *(FI_SWEEPEVENT *const *)vb;
    return fi_event_compare(a, b);
}

/* -------------------------------------------------------------------------- */
/* Greiner–Hormann style reconstruction after full edge subdivision */
/* (segment labeling / contour tracing; pairs with Martinez segment view)   */
/* -------------------------------------------------------------------------- */

typedef struct GHVert {
    FI_POINT_D p;
    struct GHVert *next;
    struct GHVert *prev;
    bool is_intersect;
    bool visited;
    bool entry; /* meaning depends on gh_op */
    struct GHVert *neighbor;
} GHVert;

typedef enum {
    GH_AND,
    GH_OR,
    GH_DIFF,
} GH_OP;

static GHVert *gh_new_vert(const FI_POINT_D *p, bool isect) {
    GHVert *v = calloc(1, sizeof(GHVert));
    if (!v)
        return NULL;
    v->p = *p;
    v->is_intersect = isect;
    return v;
}

static void gh_free_ring(GHVert *head) {
    if (!head)
        return;
    /* Circular list: unlink head, free the rest, then head (avoid use-after-free). */
    GHVert *v = head->next;
    while (v != head) {
        GHVert *n = v->next;
        free(v);
        v = n;
    }
    free(head);
}

static GHVert *gh_build_ring(const FI_POINT_D *pts, int n) {
    if (n < 3)
        return NULL;
    GHVert **tab = calloc((size_t)n, sizeof(GHVert *));
    if (!tab)
        return NULL;
    for (int i = 0; i < n; i++) {
        tab[i] = gh_new_vert(&pts[i], false);
        if (!tab[i]) {
            for (int j = 0; j < i; j++)
                free(tab[j]);
            free(tab);
            return NULL;
        }
    }
    for (int i = 0; i < n; i++) {
        tab[i]->next = tab[(i + 1) % n];
        tab[i]->prev = tab[(i + n - 1) % n];
    }
    GHVert *h = tab[0];
    free(tab);
    return h;
}

static bool gh_point_in_ring(const FI_POINT_D *p, const FI_POINT_D *ring, int n) {
    bool c = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        double xi = ring[i].x, yi = ring[i].y;
        double xj = ring[j].x, yj = ring[j].y;
        double dy = yj - yi;
        if (fabs(dy) < FI_EPS)
            continue;
        if (((yi > p->y) != (yj > p->y)) &&
            (p->x < (xj - xi) * (p->y - yi) / dy + xi))
            c = !c;
    }
    return c;
}

static bool gh_seg_intersect_proper(FI_POINT_D a, FI_POINT_D b, FI_POINT_D c,
                                    FI_POINT_D d, FI_POINT_D *out) {
    double bx = b.x - a.x, by = b.y - a.y;
    double cx = c.x - a.x, cy = c.y - a.y;
    double dx = d.x - c.x, dy = d.y - c.y;
    double denom = bx * dy - by * dx;
    if (fabs(denom) < FI_EPS)
        return false;
    double t = (cx * dy - cy * dx) / denom;
    double u = (cx * by - cy * bx) / denom;
    if (t <= FI_EPS || t >= 1.0 - FI_EPS || u <= FI_EPS || u >= 1.0 - FI_EPS)
        return false;
    out->x = a.x + t * bx;
    out->y = a.y + t * by;
    return true;
}

static GHVert *gh_insert_after(GHVert *after, GHVert *nv) {
    GHVert *nxt = after->next;
    nv->prev = after;
    nv->next = nxt;
    after->next = nv;
    nxt->prev = nv;
    return nv;
}

/* Insert on directed edge after -> before (before = other endpoint of tested segment). */
static void gh_insert_on_edge(GHVert *after, GHVert *before, FI_POINT_D ip,
                              GHVert **pair_other) {
    double ax = after->p.x, ay = after->p.y;
    double bx = before->p.x, by = before->p.y;
    double elen = hypot(bx - ax, by - ay) + FI_EPS;
    double tnew = hypot(ip.x - ax, ip.y - ay) / elen;
    GHVert *cur = after;
    while (cur->next != before && cur->next->is_intersect) {
        FI_POINT_D q = cur->next->p;
        double tq = hypot(q.x - ax, q.y - ay) / elen;
        if (tnew + FI_EPS < tq)
            break;
        cur = cur->next;
    }
    GHVert *nv = gh_new_vert(&ip, true);
    gh_insert_after(cur, nv);
    *pair_other = nv;
}

static void gh_add_intersections(GHVert *subj, GHVert *clip) {
    GHVert *s = subj;
    do {
        GHVert *sn = s->next;
        GHVert *c = clip;
        do {
            GHVert *cn = c->next;
            FI_POINT_D ip;
            if (gh_seg_intersect_proper(s->p, sn->p, c->p, cn->p, &ip)) {
                GHVert *vs = NULL, *vc = NULL;
                gh_insert_on_edge(s, sn, ip, &vs);
                gh_insert_on_edge(c, cn, ip, &vc);
                vs->neighbor = vc;
                vc->neighbor = vs;
            }
            c = cn;
        } while (c != clip);
        s = sn;
    } while (s != subj);
}

/* Edge midpoint nudged toward the other polygon's centroid so in/out tests are
 * stable when the midpoint lies on a shared boundary (ray-casting is ambiguous).
 */
static FI_POINT_D gh_mid_toward_other(FI_POINT_D a, FI_POINT_D b,
                                      const FI_POINT_D *oring, int on) {
    double cx = 0, cy = 0;
    for (int i = 0; i < on; i++) {
        cx += oring[i].x;
        cy += oring[i].y;
    }
    cx /= on;
    cy /= on;
    FI_POINT_D m = {(a.x + b.x) * 0.5, (a.y + b.y) * 0.5};
    double dx = cx - m.x, dy = cy - m.y;
    double len = hypot(dx, dy) + 1e-12;
    const double nudge = 5e-3;
    FI_POINT_D r = {m.x + nudge * dx / len, m.y + nudge * dy / len};
    return r;
}

static void gh_classify(GHVert *poly, const FI_POINT_D *other_ring, int on,
                        GH_OP op, bool is_subject) {
    GHVert *v = poly;
    do {
        if (v->is_intersect) {
            FI_POINT_D m1 = gh_mid_toward_other(v->prev->p, v->p, other_ring, on);
            FI_POINT_D m2 = gh_mid_toward_other(v->p, v->next->p, other_ring, on);
            bool in1 = gh_point_in_ring(&m1, other_ring, on);
            bool in2 = gh_point_in_ring(&m2, other_ring, on);
            bool enters = !in1 && in2;
            bool exits = in1 && !in2;
            /* Intersection traces "exit" transitions; union traces "enter" (Greiner–Hormann). */
            if (op == GH_AND) {
                v->entry = exits;
            } else if (op == GH_OR) {
                v->entry = enters;
            } else { /* GH_DIFF: subject exits clip; clip enters subject */
                v->entry = is_subject ? exits : enters;
            }
        }
        v = v->next;
    } while (v != poly);
}

static GHVert *gh_find_start_on(GHVert *head) {
    GHVert *v = head;
    do {
        if (v->is_intersect && !v->visited && v->entry)
            return v;
        v = v->next;
    } while (v != head);
    return NULL;
}

static int gh_append_pt(FI_PATH **out, FI_POINT_D p) {
    bool need_move =
        (*out == NULL ||
         (*out)->meta == NULL || (*out)->meta->last == NULL ||
         (*out)->meta->last->section.type == FI_SEG_END);
    if (!need_move) {
        FI_PATH *L = (*out)->meta->last;
        if (L->section.n_point > 0 &&
            (L->section.type == FI_SEG_LINE || L->section.type == FI_SEG_MOVE)) {
            FI_POINT_D q = L->section.points[0];
            if (fabs(q.x - p.x) < 1e-5 && fabs(q.y - p.y) < 1e-5)
                return 0; /* same point after subject/clip handoff at intersection */
        }
    }
    if (need_move) {
        if (fi_append_new_seg(out, FI_SEG_MOVE) != 0)
            return -1;
        (*out)->meta->last->section.points[0] = p;
    } else {
        if (fi_append_new_seg(out, FI_SEG_LINE) != 0)
            return -1;
        (*out)->meta->last->section.points[0] = p;
    }
    return 0;
}

/* Intersection / union: at crossing jump to neighbor, then always step along
 * the current polygon (Greiner-Hormann). Without that, trace stays on one edge.
 */
static int gh_trace_forward(GHVert *start, FI_PATH **out) {
    GHVert *v = start;
    int guard = 0;
    const int guard_max = 1000000;
    do {
        if (guard++ > guard_max)
            return -1;
        if (gh_append_pt(out, v->p) != 0)
            return -1;
        if (v->is_intersect) {
            v->visited = true;
            if (v->neighbor)
                v->neighbor->visited = true;
            v = v->neighbor;
        }
        v = v->next;
    } while (v != start);
    if (fi_append_new_seg(out, FI_SEG_END) != 0)
        return -1;
    return 0;
}

/* Difference S \ C: forward on subject, backward on clip between intersections. */
static int gh_trace_diff(GHVert *start, FI_PATH **out) {
    GHVert *v = start;
    bool on_subj = true;
    int guard = 0;
    const int guard_max = 1000000;
    do {
        if (guard++ > guard_max)
            return -1;
        if (gh_append_pt(out, v->p) != 0)
            return -1;
        if (v->is_intersect) {
            v->visited = true;
            if (v->neighbor)
                v->neighbor->visited = true;
            v = v->neighbor;
            on_subj = !on_subj;
        }
        v = on_subj ? v->next : v->prev;
    } while (v != start);
    if (fi_append_new_seg(out, FI_SEG_END) != 0)
        return -1;
    return 0;
}

static int gh_boolean_ring(const FI_POINT_D *s, int ns, const FI_POINT_D *c,
                           int nc, GH_OP op, FI_PATH **out) {
    if (ns < 3 || nc < 3)
        return -1;
    GHVert *hs = gh_build_ring(s, ns);
    GHVert *hc = gh_build_ring(c, nc);
    if (!hs || !hc) {
        gh_free_ring(hs);
        gh_free_ring(hc);
        return -1;
    }
    gh_add_intersections(hs, hc);

    gh_classify(hs, c, nc, op, true);
    gh_classify(hc, s, ns, op, false);

    while (1) {
        GHVert *st = gh_find_start_on(hs);
        if (!st)
            break;
        int tr = (op == GH_DIFF) ? gh_trace_diff(st, out)
                                 : gh_trace_forward(st, out);
        if (tr != 0) {
            gh_free_ring(hs);
            gh_free_ring(hc);
            return -1;
        }
    }

    if (op == GH_OR) {
        while (1) {
            GHVert *st = gh_find_start_on(hc);
            if (!st)
                break;
            if (gh_trace_forward(st, out) != 0) {
                gh_free_ring(hs);
                gh_free_ring(hc);
                return -1;
            }
        }
    }

    gh_free_ring(hs);
    gh_free_ring(hc);
    return 0;
}

/* Copy ring to new path as single closed subpath. */
static int fi_path_from_ring(const FI_POINT_D *r, int n, FI_PATH **out) {
    *out = NULL;
    if (n < 3)
        return -1;
    if (fi_append_new_seg(out, FI_SEG_MOVE) != 0)
        return -1;
    (*out)->meta->last->section.points[0] = r[0];
    for (int i = 1; i < n; i++) {
        if (fi_append_new_seg(out, FI_SEG_LINE) != 0)
            return -1;
        (*out)->meta->last->section.points[0] = r[i];
    }
    if (fi_append_new_seg(out, FI_SEG_END) != 0)
        return -1;
    return 0;
}

static int fi_extract_first_ring(FI_PATH *path, FI_POINT_D **ring, int *n) {
    *ring = NULL;
    *n = 0;
    int cap = 0;
    FI_POINT_D *buf = NULL;
    bool in_sub = false;

    for (FI_PATH *w = path; w != NULL; w = w->next) {
        switch (w->section.type) {
        case FI_SEG_MOVE:
            if (in_sub) {
                free(buf);
                return -1;
            }
            in_sub = true;
            *n = 0;
            if (1 > cap) {
                cap = 8;
                FI_POINT_D *nb = realloc(buf, (size_t)cap * sizeof(*nb));
                if (!nb) {
                    free(buf);
                    return -1;
                }
                buf = nb;
            }
            buf[0] = w->section.points[0];
            *n = 1;
            break;
        case FI_SEG_LINE:
            if (!in_sub) {
                free(buf);
                return -1;
            }
            if (*n + 1 > cap) {
                cap = cap ? cap * 2 : 8;
                FI_POINT_D *nb = realloc(buf, (size_t)cap * sizeof(*nb));
                if (!nb) {
                    free(buf);
                    return -1;
                }
                buf = nb;
            }
            buf[*n] = w->section.points[0];
            (*n)++;
            break;
        case FI_SEG_END:
            if (!in_sub || *n < 3) {
                free(buf);
                return -1;
            }
            *ring = buf;
            return 0;
        default:
            break;
        }
    }
    free(buf);
    return -1;
}

static void fi_path_concat(FI_PATH *a, FI_PATH *b) {
    if (!a || !b)
        return;
    FI_META *m = a->meta;
    FI_META *bm = b->meta; /* before nodes are repointed, b->meta == bm */
    FI_PATH *last = m->last;
    FI_PATH *bf = b;
    /* steal b's nodes into a's meta */
    while (bf != NULL) {
        FI_PATH *nx = bf->next;
        bf->meta = m;
        bf->prev = last;
        last->next = bf;
        last = bf;
        bf = nx;
    }
    m->last = last;
    m->n_total += bm->n_total;
    m->n_end += bm->n_end;
    m->n_move += bm->n_move;
    m->n_line += bm->n_line;
    m->n_arc += bm->n_arc;
    m->n_qbez += bm->n_qbez;
    m->n_cbez += bm->n_cbez;
    free(bm);
}

/* Simplified boolean when no crossings: containment-only cases. */
static int fi_clip_containment_only(const FI_POINT_D *s, int ns,
                                    const FI_POINT_D *c, int nc, FI_OPS ops,
                                    FI_PATH **out) {
    bool s_in_c = gh_point_in_ring(&s[0], c, nc);
    bool c_in_s = gh_point_in_ring(&c[0], s, ns);
    *out = NULL;
    switch (ops) {
    case FI_AND:
        if (s_in_c)
            return fi_path_from_ring(s, ns, out);
        if (c_in_s)
            return fi_path_from_ring(c, nc, out);
        return 0;
    case FI_OR:
        if (s_in_c)
            return fi_path_from_ring(c, nc, out);
        if (c_in_s)
            return fi_path_from_ring(s, ns, out);
        {
            FI_PATH *p1 = NULL, *p2 = NULL;
            if (fi_path_from_ring(s, ns, &p1) != 0)
                return -1;
            if (fi_path_from_ring(c, nc, &p2) != 0) {
                fi_free_path(p1);
                return -1;
            }
            fi_path_concat(p1, p2);
            *out = p1;
            return 0;
        }
    case FI_DIFF:
        if (s_in_c)
            return 0;
        return fi_path_from_ring(s, ns, out);
    case FI_XOR:
        if (s_in_c && c_in_s)
            return 0;
        if (s_in_c)
            return fi_path_from_ring(c, nc, out);
        if (c_in_s)
            return fi_path_from_ring(s, ns, out);
        {
            FI_PATH *p1 = NULL, *p2 = NULL;
            if (fi_path_from_ring(s, ns, &p1) != 0)
                return -1;
            if (fi_path_from_ring(c, nc, &p2) != 0) {
                fi_free_path(p1);
                return -1;
            }
            fi_path_concat(p1, p2);
            *out = p1;
            return 0;
        }
    default:
        return -1;
    }
}

int fi_clip(FI_PATH *p1, FI_PATH *p2, FI_OPS ops, FI_PATH **out) {
    *out = NULL;
    if (!p1 || !p2 || !out)
        return -1;
    int e1 = fi_validate_path(p1);
    if (e1 != 0)
        return e1;
    int e2 = fi_validate_path(p2);
    if (e2 != 0)
        return e2;

    FI_PATH *l1 = NULL, *l2 = NULL;
    fi_copy_path(p1, &l1);
    fi_copy_path(p2, &l2);
    fi_linearize(&l1);
    fi_linearize(&l2);

    FI_POINT_D *rs = NULL, *rc = NULL;
    int ns = 0, nc = 0;
    if (fi_extract_first_ring(l1, &rs, &ns) != 0 ||
        fi_extract_first_ring(l2, &rc, &nc) != 0) {
        fi_free_path(l1);
        fi_free_path(l2);
        return -1;
    }

    /* Crossing test: any proper intersection? */
    bool any_cross = false;
    for (int i = 0; i < ns && !any_cross; i++) {
        FI_POINT_D a = rs[i], b = rs[(i + 1) % ns];
        for (int j = 0; j < nc; j++) {
            FI_POINT_D c0 = rc[j], d0 = rc[(j + 1) % nc];
            FI_POINT_D ip;
            if (gh_seg_intersect_proper(a, b, c0, d0, &ip)) {
                any_cross = true;
                break;
            }
        }
    }

    int ret = 0;
    if (!any_cross) {
        ret = fi_clip_containment_only(rs, ns, rc, nc, ops, out);
        free(rs);
        free(rc);
        fi_free_path(l1);
        fi_free_path(l2);
        return ret;
    }

    if (ops == FI_XOR) {
        FI_PATH *d1 = NULL, *d2 = NULL;
        int r1 = fi_clip(p1, p2, FI_DIFF, &d1);
        int r2 = fi_clip(p2, p1, FI_DIFF, &d2);
        free(rs);
        free(rc);
        fi_free_path(l1);
        fi_free_path(l2);
        if (r1 != 0 || r2 != 0) {
            fi_free_path(d1);
            fi_free_path(d2);
            return -1;
        }
        if (d1 == NULL && d2 == NULL) {
            *out = NULL;
            return 0;
        }
        if (d1 == NULL) {
            *out = d2;
            return 0;
        }
        if (d2 == NULL) {
            *out = d1;
            return 0;
        }
        fi_path_concat(d1, d2);
        *out = d1;
        return 0;
    }

    GH_OP gop = GH_AND;
    if (ops == FI_OR)
        gop = GH_OR;
    else if (ops == FI_DIFF)
        gop = GH_DIFF;
    else if (ops == FI_AND)
        gop = GH_AND;

    ret = gh_boolean_ring(rs, ns, rc, nc, gop, out);
    free(rs);
    free(rc);
    fi_free_path(l1);
    fi_free_path(l2);
    return ret;
}

int fi_compare_point(FI_POINT_D p1, FI_POINT_D p2) {
    int ret = 0;
    if (p1.x < p2.x)
        ret = -1;
    if (p1.x == p2.x) {
        if (p1.y < p2.y)
            ret = -1;
        if (p1.y == p2.y)
            ret = 0;
        if (p1.y > p2.y)
            ret = 1;
    }
    if (p1.x > p2.x)
        ret = 1;
    return ret;
}

int fi_compare_x(const void *in_1, const void *in_2) {
    FI_PATH **seg_1 = (FI_PATH **)in_1;
    FI_PATH **seg_2 = (FI_PATH **)in_2;
    int n_point_1 = (*seg_1)->section.n_point;
    int n_point_2 = (*seg_2)->section.n_point;

    // if it's a segment with no points (like Z)
    if (n_point_1 == 0)
        return 1;
    if (n_point_2 == 0)
        return -1;

    // last point index
    int l1 = n_point_1 - 1;
    int l2 = n_point_2 - 1;
    FI_POINT_D p1 = (*seg_1)->section.points[l1];
    FI_POINT_D p2 = (*seg_2)->section.points[l2];
    return fi_compare_point(p1, p2);
}

void fi_sort_path(FI_PATH **table_path_in, size_t table_len, FI_PATH ***out,
                  size_t *len_out) {
    int len_seg = 0;
    for (int i = 0; i < table_len; i++) {
        len_seg += table_path_in[i]->meta->n_total;
    }
    FI_PATH **tmp_out = calloc(len_seg, sizeof(FI_PATH *));
    size_t len_tmp_out = 0;
    for (int i = 0; i < table_len; i++) {
        FI_PATH *tmp = table_path_in[i];
        while (tmp != NULL) {
            tmp_out[len_tmp_out] = tmp;
            tmp = tmp->next;
            len_tmp_out++;
        }
    }
    qsort(tmp_out, len_tmp_out, sizeof(FI_PATH *), fi_compare_x);
    *out = tmp_out;
    *len_out = len_tmp_out;
}

bool fi_is_left_event(FI_SWEEPEVENT *event) {
    if (event == NULL || event->other == NULL)
        return false;
    int cmp = fi_compare_point(event->point, event->other->point);
    return (cmp < 0);
}

int fi_validate_path(FI_PATH *path) {
    bool in_path = false;
    int counter = 0;
    FI_PATH *tmp = path;
    while (tmp != NULL) {
        FI_SEG_TYPE type = tmp->section.type;
        switch (type) {
        case FI_SEG_END:
            if (!in_path)
                return ERR_PATH_NO_MZ;
            if (counter < 2)
                return ERR_PATH_SECTION_TOO_SHORT;
            in_path = false;
            break;
        case FI_SEG_MOVE:
            if (in_path)
                return ERR_PATH_NO_MZ;
            in_path = true;
            counter = 0;
            break;
        case FI_SEG_LINE:
        case FI_SEG_ARC:
        case FI_SEG_QUA_BEZIER:
        case FI_SEG_CUB_BEZIER:
            if (!in_path)
                return ERR_PATH_NO_MZ;
            counter++;
        }
        tmp = tmp->next;
    }
    if (in_path)
        return ERR_PATH_NO_MZ;
    else
        return 0;
}

void fi_insert_events(FI_PATH *path, FI_SWEEPEVENT **event_queue,
                      FI_POLYGON_TYPE poly_kind) {
    FI_PATH *tmp = path;
    FI_SWEEPEVENT *segment_start = NULL;
    FI_SWEEPEVENT *last_segment = NULL;
    FI_SWEEPEVENT *ret = NULL;

    while (tmp != NULL) {
        FI_POINT_D *pt = tmp->section.points;
        int pt_index = tmp->section.n_point - 1;
        FI_SEG_TYPE seg_type = tmp->section.type;
        /*
         * for each point, we create 2 events:
         * - one for the segment prev_point <-> current_point
         * - one for the segment current_point <-> next_point
         */
        FI_SWEEPEVENT *new_event_prev = calloc(1, sizeof(FI_SWEEPEVENT));
        FI_SWEEPEVENT *new_event_next = calloc(1, sizeof(FI_SWEEPEVENT));
        if (!new_event_prev || !new_event_next) {
            free(new_event_prev);
            free(new_event_next);
            return;
        }
        if (ret == NULL)
            ret = new_event_prev;
        switch (seg_type) {
        case FI_SEG_END:
            if (last_segment != NULL && segment_start != NULL) {
                segment_start->other = last_segment;
                segment_start->is_left_event =
                    fi_is_left_event(segment_start);
                last_segment->other = segment_start;
                last_segment->is_left_event = fi_is_left_event(last_segment);
            }
            free(new_event_prev);
            free(new_event_next);
            break;
        case FI_SEG_LINE:
        case FI_SEG_ARC:
        case FI_SEG_QUA_BEZIER:
        case FI_SEG_CUB_BEZIER:
        case FI_SEG_MOVE:
            if (last_segment != NULL) {
                last_segment->other = new_event_prev;
                last_segment->is_left_event = fi_is_left_event(last_segment);
                last_segment->next = new_event_prev;
            }
            new_event_prev->other = last_segment;
            new_event_prev->is_left_event = fi_is_left_event(new_event_prev);
            new_event_prev->point = pt[pt_index];
            new_event_prev->polygon_type = poly_kind;
            new_event_prev->next = new_event_next;
            new_event_next->prev = new_event_prev;
            new_event_next->point = pt[pt_index];
            new_event_next->polygon_type = poly_kind;
            last_segment = new_event_next;
            break;
        }
        if (seg_type == FI_SEG_MOVE)
            segment_start = new_event_prev;
        tmp = tmp->next;
    }
    if (*event_queue != NULL && last_segment != NULL) {
        last_segment->next = *event_queue;
        (*event_queue)->prev = last_segment;
    }
    *event_queue = ret;
}

void fi_sort_events(FI_SWEEPEVENT **event_queue) {
    if (event_queue == NULL || *event_queue == NULL)
        return;

    fi_event_array arr = {0};
    FI_SWEEPEVENT *w = *event_queue;
    /* Walk forward from head; list may not wrap, tail->next may be NULL or next chain. */
    while (w != NULL) {
        if (fi_event_array_push(&arr, w) != 0) {
            free(arr.buf);
            return;
        }
        w = w->next;
    }
    if (arr.n == 0) {
        free(arr.buf);
        return;
    }
    qsort(arr.buf, arr.n, sizeof(arr.buf[0]), fi_event_cmp_qsort);
    for (size_t i = 0; i < arr.n; i++) {
        arr.buf[i]->prev = (i == 0) ? NULL : arr.buf[i - 1];
        arr.buf[i]->next = (i + 1 < arr.n) ? arr.buf[i + 1] : NULL;
    }
    *event_queue = arr.buf[0];
    free(arr.buf);
}

void fi_create_sweepevent_queue(FI_PATH *path_subject, FI_PATH *path_clip,
                                FI_SWEEPEVENT **event_queue) {
    *event_queue = NULL;
    fi_insert_events(path_subject, event_queue, FI_SUBJECT);
    fi_insert_events(path_clip, event_queue, FI_CLIPPED);
    fi_sort_events(event_queue);
}
