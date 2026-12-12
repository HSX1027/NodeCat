#ifndef GNSS_PARSE_H
#define GNSS_PARSE_H

/**
 * @file gnss_parse.h
 * @brief GNSS NMEA 解析 (ATGM336H, 9600bps)。
 * 纯 C 头文件, 无硬件依赖, 可宿主机单元测试。
 * 支持 $GPGGA / $GNGGA / $BDGGA / $GBGGA 定位句, 提取 经纬度(十进制度)/海拔/定位质量/卫星数。
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>

typedef struct {
  float lat;      /* 十进制度, 正=北 */
  float lon;      /* 十进制度, 正=东 */
  float alt_m;    /* 海拔米 */
  uint8_t fix;    /* 0=无定位 1=GPS 2=DGPS */
  uint8_t sats;   /* 参与定位卫星数 */
} gnss_fix_t;

#ifdef __cplusplus
extern "C" {
#endif

/* 取第 idx 个逗号分隔字段 (0-based). 越界返回空串. */
static inline const char* gnss_field(const char* s, int idx) {
  int i = 0;
  while (i < idx) {
    const char* c = strchr(s, ',');
    if (!c) return "";
    s = c + 1;
    i++;
  }
  return s;
}

/* "DDMM.MMMM"(lat) 或 "DDDMM.MMMM"(lon) -> 十进制度; hem 为 N/S/E/W */
static inline float gnss_dm_deg(const char* s, char hem) {
  const char* dot = strchr(s, '.');
  if (!dot) return 0.0f;
  int ilen = (int)(dot - s);
  if (ilen < 3) return 0.0f;   /* 至少 DDM */
  int dlen = ilen - 2;         /* 末两位是分 */
  char tmp[24];
  memcpy(tmp, s, dlen); tmp[dlen] = 0;
  float deg = (float)atof(tmp);
  float mn = (float)atof(s + dlen);
  float v = deg + mn / 60.0f;
  if (hem == 'S' || hem == 'W') v = -v;
  return v;
}

/* 解析 GGA 句. 返回是否提取到坐标 (不含校验和校验, 容错). */
static inline bool gnss_parse_gga(const char* s, gnss_fix_t* out) {
  if (!s || !out) return false;
  const char* p = s;
  if (*p == '$') p++;
  if (!(((p[0] == 'G' && (p[1] == 'P' || p[1] == 'N' || p[1] == 'B')) ||
         (p[0] == 'B' && p[1] == 'D')) &&
        p[2] == 'G' && p[3] == 'G' && p[4] == 'A' && p[5] == ','))
    return false;

  const char* f2 = gnss_field(p, 2);  /* lat */
  const char* f3 = gnss_field(p, 3);  /* N/S */
  const char* f4 = gnss_field(p, 4);  /* lon */
  const char* f5 = gnss_field(p, 5);  /* E/W */
  const char* f6 = gnss_field(p, 6);  /* fix */
  const char* f7 = gnss_field(p, 7);  /* sats */
  const char* f9 = gnss_field(p, 9);  /* alt */
  if (!f2[0] || !f4[0]) return false;

  out->lat = gnss_dm_deg(f2, f3[0]);
  out->lon = gnss_dm_deg(f4, f5[0]);
  out->alt_m = (float)atof(f9);
  out->fix = (uint8_t)atoi(f6);
  out->sats = (uint8_t)atoi(f7);
  return true;
}

#ifdef __cplusplus
}
#endif

#endif /* GNSS_PARSE_H */
