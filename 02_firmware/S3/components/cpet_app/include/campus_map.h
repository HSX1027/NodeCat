#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAMPUS_POLYGON_VERTEX_COUNT 16u
#define CAMPUS_BUILDING_NAME_MAX    32u
#define CAMPUS_BUILDING_ID_MAX      24u
#define CAMPUS_PLACE_LABEL_MAX      32u

#define BARO_FLOOR_HEIGHT_M         3.8f
#define BARO_FLOOR_HYSTERESIS_M     0.8f
#define BARO_PRESSURE_MIN_HPA       850.0f
#define BARO_PRESSURE_MAX_HPA       1100.0f
#define BARO_MANUAL_CAL_LOCK_MS     1800000u /* 30 min */

typedef enum {
    CAMPUS_LOC_NO_FIX   = 0, /* 无定位 / 关闭 */
    CAMPUS_LOC_OUTSIDE  = 1, /* 校外 */
    CAMPUS_LOC_INSIDE   = 2, /* 校内但未命中特定建筑 */
    CAMPUS_LOC_BUILDING = 3, /* 校内特定建筑或场地 */
} campus_loc_kind_t;

typedef struct {
    const char *id;
    const char *name;
    double      min_lat;
    double      max_lat;
    double      min_lon;
    double      max_lon;
    int8_t      min_floor;  /* -1=有地下层; 0=露天场地; 1=地上 */
    int8_t      max_floors; /* 0=露天场地(不显示楼层); >=1=最高楼层 */
} campus_building_t;

typedef struct {
    campus_loc_kind_t kind;
    int16_t           building_idx; /* >=0 仅当 kind == CAMPUS_LOC_BUILDING */
    char              name[CAMPUS_BUILDING_NAME_MAX];
    int8_t            min_floor;
    int8_t            max_floors;
    float             dist_to_edge_m; /* 0.0f 表示 BBox 内, >0 表示容差吸附距离 */
} campus_match_t;

typedef struct {
    float    p0_hpa;             /* 1F 基准气压 (hPa), <=0 表示未标定 */
    bool     calibrated;
    int8_t   current_floor;      /* 未标定=0, 有效楼层 ...,-2,-1,1,2,... */
    float    last_p_hpa;
    float    last_delta_h_m;
    bool     has_manual_cal;
    uint32_t last_manual_cal_ms;
} baro_floor_t;

/* ── 校园电子围栏与建筑查询 ── */

bool campus_map_point_in_polygon(double lat, double lon);

void campus_map_match(bool fix_valid, double lat, double lon, campus_match_t *out);

size_t campus_map_building_count(void);
const campus_building_t *campus_map_building_at(size_t idx);

bool campus_map_find_by_name(const char *name, double *out_lat, double *out_lon);

/* ── 气压计楼层估计 ── */

void baro_floor_init(baro_floor_t *st, float saved_p0_hpa);
bool baro_floor_pressure_valid(float p_hpa);

bool baro_floor_calibrate(baro_floor_t *st, float cur_p_hpa, int8_t known_floor, uint32_t now_ms);

int8_t baro_floor_update(baro_floor_t *st, float p_hpa);

void baro_floor_auto_anchor_outdoor(baro_floor_t *st,
                                    float cur_p_hpa,
                                    bool gps_fix_valid,
                                    bool gps_is_cached,
                                    const campus_match_t *match,
                                    uint32_t now_ms);

int8_t campus_map_clamp_floor(const campus_match_t *m, int8_t raw_floor);

/* 输出示例："教学楼A 3F" / "实验楼 B1" / "教学楼A" / "操场" / "校内" / "校外" / "待定位" */
void campus_map_format_place(const campus_match_t *m, int8_t floor, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
