#include "campus_map.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kCampusRefLatDeg = 30.0000;
constexpr double kMetersPerDegLat = 111320.0;
constexpr double kMetersPerDegLon = 111320.0 * 0.8660254037844386; /* cos(30.0 deg) */

constexpr float kCampusBoundaryTolM = 10.0f;
constexpr float kBuildingMatchTolM  = 12.0f;

struct LatLonPt {
    double lat;
    double lon;
};

/* 示例校园（虚构坐标 30.0000..30.0030, 120.0000..120.0040）16 顶点校园电子围栏多边形，含东北与东南凹角 */
constexpr LatLonPt kCampusPolygon[CAMPUS_POLYGON_VERTEX_COUNT] = {
    {30.00300, 120.00000}, /* NW */
    {30.00300, 120.00100}, /* W-N */
    {30.00300, 120.00200}, /* N-bend */
    {30.00300, 120.00280}, /* NE-main */
    {30.00220, 120.00280}, /* 东北缺口西侧内角 */
    {30.00220, 120.00350}, /* 东北缺口南沿 */
    {30.00300, 120.00350}, /* E-NE */
    {30.00300, 120.00400}, /* NE-corner */
    {30.00180, 120.00400}, /* E-edge */
    {30.00060, 120.00400}, /* SE-in */
    {30.00060, 120.00330}, /* 东南缺口北角 */
    {30.00000, 120.00330}, /* 东南缺口西角 */
    {30.00000, 120.00200}, /* S-mid */
    {30.00000, 120.00120}, /* SW-bend */
    {30.00000, 120.00050}, /* SW-edge */
    {30.00000, 120.00000}, /* SW */
};

/* 23 处虚构示例校内建筑/场地表 */
constexpr campus_building_t kCampusBuildings[] = {
    {"bldg_a",           "教学楼A",       30.00075, 30.00105, 120.00170, 120.00215,  1, 5},
    {"bldg_b",           "教学楼B",       30.00190, 30.00215, 120.00245, 120.00290,  1, 5},
    {"bldg_d",           "东教学楼",      30.00190, 30.00215, 120.00170, 120.00215,  1, 5},
    {"bldg_c",           "西教学楼",      30.00190, 30.00215, 120.00095, 120.00140,  1, 5},
    {"library",          "图书馆",        30.00130, 30.00160, 120.00095, 120.00140,  1, 4},
    {"arts_bldg",        "艺术楼",        30.00075, 30.00105, 120.00095, 120.00140,  1, 5},
    {"gym",              "体育馆",        30.00250, 30.00280, 120.00355, 120.00390,  1, 3},
    {"exhibit_hall",     "展览馆",        30.00075, 30.00105, 120.00320, 120.00385,  1, 3},
    {"dorm_student",     "学生公寓",      30.00250, 30.00280, 120.00020, 120.00065,  1, 6},
    {"canteen",          "食堂",          30.00250, 30.00280, 120.00095, 120.00140,  1, 5},
    {"playground",       "操场",          30.00130, 30.00160, 120.00020, 120.00065,  0, 0},
    {"basement_hall",    "地下活动室",    30.00190, 30.00215, 120.00020, 120.00065, -1, 2},
    {"west_pitch",       "足球场",        30.00015, 30.00045, 120.00020, 120.00065,  0, 0},
    {"tennis_court",     "网球场",        30.00075, 30.00105, 120.00245, 120.00290,  0, 0},
    {"basketball_court", "篮球场",        30.00130, 30.00160, 120.00320, 120.00385,  0, 0},
    {"badminton_court",  "羽毛球场",      30.00190, 30.00215, 120.00320, 120.00385,  0, 0},
    {"main_plaza",       "广场",          30.00130, 30.00160, 120.00245, 120.00290,  0, 0},
    {"garden",           "花园",          30.00130, 30.00160, 120.00170, 120.00215,  0, 0},
    {"grove",            "林荫区",        30.00015, 30.00045, 120.00095, 120.00140,  0, 0},
    {"lab_bldg",         "实验楼",        30.00015, 30.00045, 120.00170, 120.00215, -1, 2},
    {"gate_house",       "门卫室",        30.00015, 30.00045, 120.00245, 120.00290,  1, 2},
    {"annex_b",          "附属楼B",       30.00250, 30.00280, 120.00170, 120.00215,  1, 3},
    {"annex_a",          "附属楼A",       30.00250, 30.00280, 120.00238, 120.00268,  1, 2},
};

constexpr size_t kCampusBuildingCount = sizeof(kCampusBuildings) / sizeof(kCampusBuildings[0]);

inline void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

inline double point_to_segment_dist_m(double lat, double lon, LatLonPt a, LatLonPt b) {
    const double px = (lon - a.lon) * kMetersPerDegLon;
    const double py = (lat - a.lat) * kMetersPerDegLat;
    const double vx = (b.lon - a.lon) * kMetersPerDegLon;
    const double vy = (b.lat - a.lat) * kMetersPerDegLat;
    const double len2 = vx * vx + vy * vy;
    double t = (len2 > 1e-12) ? ((px * vx + py * vy) / len2) : 0.0;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    const double dx = px - t * vx;
    const double dy = py - t * vy;
    return sqrt(dx * dx + dy * dy);
}

inline double point_to_bbox_dist_m(double lat, double lon, const campus_building_t &b) {
    double clat = lat;
    if (clat < b.min_lat) clat = b.min_lat;
    if (clat > b.max_lat) clat = b.max_lat;

    double clon = lon;
    if (clon < b.min_lon) clon = b.min_lon;
    if (clon > b.max_lon) clon = b.max_lon;

    const double dlat_m = (lat - clat) * kMetersPerDegLat;
    const double dlon_m = (lon - clon) * kMetersPerDegLon;
    return sqrt(dlat_m * dlat_m + dlon_m * dlon_m);
}

inline double point_to_bbox_center_dist_m(double lat, double lon, const campus_building_t &b) {
    const double mid_lat = 0.5 * (b.min_lat + b.max_lat);
    const double mid_lon = 0.5 * (b.min_lon + b.max_lon);
    const double dlat_m = (lat - mid_lat) * kMetersPerDegLat;
    const double dlon_m = (lon - mid_lon) * kMetersPerDegLon;
    return sqrt(dlat_m * dlat_m + dlon_m * dlon_m);
}

inline bool str_eq_ascii_nocase(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0');
}

/* 楼层转连续序数（跳过 0 层）：1F->0, 2F->1, B1->-1, B2->-2 */
inline int floor_to_idx(int8_t f) {
    return (f > 0) ? ((int)f - 1) : (int)f;
}

inline int8_t idx_to_floor(int idx) {
    return (idx >= 0) ? (int8_t)(idx + 1) : (int8_t)idx;
}

} /* namespace */

extern "C" bool campus_map_point_in_polygon(double lat, double lon) {
    if (!isfinite(lat) || !isfinite(lon)) return false;
    /* 快速粗剪：距离校园外接矩形超过 1km 直接判定校外 */
    if (fabs(lat - 30.0015) > 0.02 || fabs(lon - 120.0020) > 0.02) {
        return false;
    }

    /* Ray-Casting 多边形内外判定 */
    bool inside = false;
    for (size_t i = 0, j = CAMPUS_POLYGON_VERTEX_COUNT - 1; i < CAMPUS_POLYGON_VERTEX_COUNT; j = i++) {
        const double yi = kCampusPolygon[i].lat;
        const double xi = kCampusPolygon[i].lon;
        const double yj = kCampusPolygon[j].lat;
        const double xj = kCampusPolygon[j].lon;
        const bool intersect = ((yi > lat) != (yj > lat)) &&
                               (lon < (xj - xi) * (lat - yi) / ((yj - yi) != 0.0 ? (yj - yi) : 1e-15) + xi);
        if (intersect) inside = !inside;
    }
    if (inside) return true;

    /* 边界 10m 容差（应对校门/人行道边缘 GPS 漂移） */
    for (size_t i = 0; i < CAMPUS_POLYGON_VERTEX_COUNT; ++i) {
        const size_t next = (i + 1u) % CAMPUS_POLYGON_VERTEX_COUNT;
        if (point_to_segment_dist_m(lat, lon, kCampusPolygon[i], kCampusPolygon[next]) <= (double)kCampusBoundaryTolM) {
            return true;
        }
    }
    return false;
}

extern "C" void campus_map_match(bool fix_valid, double lat, double lon, campus_match_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->building_idx = -1;

    if (!fix_valid || !isfinite(lat) || !isfinite(lon) || (fabs(lat) < 1e-6 && fabs(lon) < 1e-6)) {
        out->kind = CAMPUS_LOC_NO_FIX;
        safe_copy(out->name, sizeof(out->name), "待定位");
        return;
    }

    /* 1. 精确命中校内 23 处建筑/场地 BBox（确保多边形边界微差时已知校内建筑仍可命中，如体育馆） */
    int best_exact = -1;
    double best_exact_center = 1e12;
    for (size_t i = 0; i < kCampusBuildingCount; ++i) {
        const campus_building_t &b = kCampusBuildings[i];
        if (lat >= b.min_lat && lat <= b.max_lat && lon >= b.min_lon && lon <= b.max_lon) {
            const double cd = point_to_bbox_center_dist_m(lat, lon, b);
            if (best_exact < 0 || cd < best_exact_center) {
                best_exact = (int)i;
                best_exact_center = cd;
            }
        }
    }
    if (best_exact >= 0) {
        const campus_building_t &b = kCampusBuildings[best_exact];
        out->kind = CAMPUS_LOC_BUILDING;
        out->building_idx = (int16_t)best_exact;
        safe_copy(out->name, sizeof(out->name), b.name);
        out->min_floor = b.min_floor;
        out->max_floors = b.max_floors;
        out->dist_to_edge_m = 0.0f;
        return;
    }

    if (!campus_map_point_in_polygon(lat, lon)) {
        out->kind = CAMPUS_LOC_OUTSIDE;
        safe_copy(out->name, sizeof(out->name), "校外");
        return;
    }

    /* 2. 未精确命中时，在 12m 吸附容差内选边缘最近建筑 */
    int best_near = -1;
    double best_edge_d = (double)kBuildingMatchTolM + 1e-6;
    double best_near_center = 1e12;
    for (size_t i = 0; i < kCampusBuildingCount; ++i) {
        const campus_building_t &b = kCampusBuildings[i];
        const double ed = point_to_bbox_dist_m(lat, lon, b);
        if (ed <= (double)kBuildingMatchTolM) {
            const double cd = point_to_bbox_center_dist_m(lat, lon, b);
            if (best_near < 0 || ed < best_edge_d - 0.05 ||
                (fabs(ed - best_edge_d) <= 0.05 && cd < best_near_center)) {
                best_near = (int)i;
                best_edge_d = ed;
                best_near_center = cd;
            }
        }
    }
    if (best_near >= 0) {
        const campus_building_t &b = kCampusBuildings[best_near];
        out->kind = CAMPUS_LOC_BUILDING;
        out->building_idx = (int16_t)best_near;
        safe_copy(out->name, sizeof(out->name), b.name);
        out->min_floor = b.min_floor;
        out->max_floors = b.max_floors;
        out->dist_to_edge_m = (float)best_edge_d;
        return;
    }

    /* 3. 在校园多边形内但不在任何建筑/场地附近 */
    out->kind = CAMPUS_LOC_INSIDE;
    safe_copy(out->name, sizeof(out->name), "校内");
}

extern "C" size_t campus_map_building_count(void) {
    return kCampusBuildingCount;
}

extern "C" const campus_building_t *campus_map_building_at(size_t idx) {
    if (idx >= kCampusBuildingCount) return nullptr;
    return &kCampusBuildings[idx];
}

extern "C" bool campus_map_find_by_name(const char *name, double *out_lat, double *out_lon) {
    if (!name || !name[0]) return false;
    for (size_t i = 0; i < kCampusBuildingCount; ++i) {
        const campus_building_t &b = kCampusBuildings[i];
        if (strcmp(name, b.name) == 0 || str_eq_ascii_nocase(name, b.id)) {
            if (out_lat) *out_lat = 0.5 * (b.min_lat + b.max_lat);
            if (out_lon) *out_lon = 0.5 * (b.min_lon + b.max_lon);
            return true;
        }
    }
    return false;
}

extern "C" bool baro_floor_pressure_valid(float p_hpa) {
    return isfinite(p_hpa) && p_hpa >= BARO_PRESSURE_MIN_HPA && p_hpa <= BARO_PRESSURE_MAX_HPA;
}

extern "C" void baro_floor_init(baro_floor_t *st, float saved_p0_hpa) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    if (baro_floor_pressure_valid(saved_p0_hpa)) {
        st->p0_hpa = saved_p0_hpa;
        st->calibrated = true;
    }
}

extern "C" bool baro_floor_calibrate(baro_floor_t *st, float cur_p_hpa, int8_t known_floor, uint32_t now_ms) {
    if (!st || !baro_floor_pressure_valid(cur_p_hpa) || known_floor == 0) {
        return false;
    }
    if (known_floor < -5 || known_floor > 30) {
        return false;
    }
    const float dh_known = (float)floor_to_idx(known_floor) * BARO_FLOOR_HEIGHT_M;
    const float ratio = 1.0f - dh_known / 44330.0f;
    if (ratio <= 0.1f) return false;
    const float p0 = cur_p_hpa / powf(ratio, 1.0f / 0.19029495f);
    if (!baro_floor_pressure_valid(p0)) return false;

    st->p0_hpa = p0;
    st->calibrated = true;
    st->current_floor = known_floor;
    st->last_p_hpa = cur_p_hpa;
    st->last_delta_h_m = dh_known;
    st->has_manual_cal = true;
    st->last_manual_cal_ms = now_ms;
    return true;
}

extern "C" int8_t baro_floor_update(baro_floor_t *st, float p_hpa) {
    if (!st) return 0;
    if (!baro_floor_pressure_valid(p_hpa)) {
        return st->calibrated ? st->current_floor : 0;
    }
    st->last_p_hpa = p_hpa;
    if (!st->calibrated || !baro_floor_pressure_valid(st->p0_hpa)) {
        st->current_floor = 0;
        st->last_delta_h_m = 0.0f;
        return 0;
    }

    const float dh = 44330.0f * (1.0f - powf(p_hpa / st->p0_hpa, 0.19029495f));
    st->last_delta_h_m = dh;

    int idx;
    if (st->current_floor == 0) {
        idx = (int)floorf((dh + 0.5f * BARO_FLOOR_HEIGHT_M) / BARO_FLOOR_HEIGHT_M);
    } else {
        idx = floor_to_idx(st->current_floor);
        while (dh > ((float)idx + 0.5f) * BARO_FLOOR_HEIGHT_M + BARO_FLOOR_HYSTERESIS_M) {
            ++idx;
        }
        while (dh < ((float)idx - 0.5f) * BARO_FLOOR_HEIGHT_M - BARO_FLOOR_HYSTERESIS_M) {
            --idx;
        }
    }

    if (idx < -5) idx = -5;
    if (idx > 29) idx = 29;
    st->current_floor = idx_to_floor(idx);
    return st->current_floor;
}

extern "C" void baro_floor_auto_anchor_outdoor(baro_floor_t *st,
                                               float cur_p_hpa,
                                               bool gps_fix_valid,
                                               bool gps_is_cached,
                                               const campus_match_t *match,
                                               uint32_t now_ms) {
    if (!st || !match || !gps_fix_valid || gps_is_cached) return;
    if (!baro_floor_pressure_valid(cur_p_hpa)) return;

    const bool is_campus_outdoor =
        (match->kind == CAMPUS_LOC_INSIDE) ||
        (match->kind == CAMPUS_LOC_BUILDING && match->max_floors == 0);
    if (!is_campus_outdoor) return;

    if (st->has_manual_cal && (uint32_t)(now_ms - st->last_manual_cal_ms) <= BARO_MANUAL_CAL_LOCK_MS) {
        return;
    }

    if (!st->calibrated || !baro_floor_pressure_valid(st->p0_hpa)) {
        st->p0_hpa = cur_p_hpa;
        st->calibrated = true;
        st->current_floor = 1;
        st->last_p_hpa = cur_p_hpa;
        st->last_delta_h_m = 0.0f;
    } else {
        st->p0_hpa = 0.9f * st->p0_hpa + 0.1f * cur_p_hpa;
        st->last_p_hpa = cur_p_hpa;
    }
}

extern "C" int8_t campus_map_clamp_floor(const campus_match_t *m, int8_t raw_floor) {
    if (!m || m->kind != CAMPUS_LOC_BUILDING || m->max_floors <= 0 || raw_floor == 0) {
        return 0;
    }
    int8_t f = raw_floor;
    if (f < m->min_floor) f = m->min_floor;
    if (f > m->max_floors) f = m->max_floors;
    if (f == 0) {
        f = (raw_floor > 0) ? 1 : -1;
        if (f > m->max_floors) f = m->max_floors;
        if (f < m->min_floor) f = m->min_floor;
    }
    return f;
}

extern "C" void campus_map_format_place(const campus_match_t *m, int8_t floor, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!m) {
        safe_copy(out, cap, "待定位");
        return;
    }
    if (m->kind != CAMPUS_LOC_BUILDING) {
        safe_copy(out, cap, m->name[0] ? m->name : "待定位");
        return;
    }
    const int8_t f = campus_map_clamp_floor(m, floor);
    if (f == 0) {
        safe_copy(out, cap, m->name);
    } else if (f < 0) {
        snprintf(out, cap, "%s B%d", m->name, (int)(-f));
    } else {
        snprintf(out, cap, "%s %dF", m->name, (int)f);
    }
}
