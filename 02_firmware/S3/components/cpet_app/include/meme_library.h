#ifndef MEME_LIBRARY_H
#define MEME_LIBRARY_H

/**
 * @file meme_library.h
 * @brief **表情包/梗图索引与检索**：把"库里有几千张图"变成"按情绪和标签找得到"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要索引，而不是一堆文件名
 * ══════════════════════════════════════════════════════════════════════════
 * 需求是"内置表情包库和微信看齐"，以及"允许 ai 根据网络热梗下载梗图和用户互动"。
 * 一堆按序号命名的图片只能**遍历**；AI 要的是"我现在有点无聊，发张合适的图" ——
 * 那需要**按情绪与标签检索**。
 *
 * ⚠️ 这里有一个刻意的边界：本模块**只描述"有什么"**，
 *    **不含任何图片数据、不读文件系统、不解码**。
 *    于是它可以完全在宿主机上被断言（包括"索引与情绪枚举是否对齐"），
 *    而"图片从哪来"（内置随固件/出厂卡、或白名单下载）是**部署问题**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 情绪词表**必须唯一**
 * ══════════════════════════════════════════════════════════════════════════
 * 项目里已经有 `emotion_engine.h` 的 `Mood`（8 个值）。
 * 本模块**不新造一套情绪枚举** —— 新造就会出现"情绪引擎说 CURIOUS、
 * 表情库说 curious_2"，而两者对不上时**没有任何东西会报错**。
 *
 * 所以这里的做法是：**用同一套 8 个词**，并由 T28 **交叉断言两者的名字表逐项一致**。
 * 这正是本项目反复用过的办法 —— 断言两份表的关系，而不是各自维护一份清单。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 标签用**位掩码**而不是字符串数组
 * ══════════════════════════════════════════════════════════════════════════
 * 理由：① 检索是"有交集吗"的位运算，没有字符串比较，也不会受大小写/错拼影响；
 *      ② 标签集合是**封闭**的（本表定义），于是"写错标签名"变成**编译期错误**；
 *      ③ 表可以放在 Flash 里，一个条目几十字节。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 情绪：**与 `emotion_engine.h` 的 `Mood` 同序同义**（由 T28 交叉断言钉住）。
 * 之所以在本层重列一遍而不是直接 include：本模块要能在**不引入情绪引擎**的
 * 场合（例如纯索引工具/宿主机小用例）独立编译。**同序同义靠测试保证。** */
typedef enum {
  MEME_MOOD_EXCITED = 0,   /* 兴奋开心 */
  MEME_MOOD_CONTENT,       /* 满足 */
  MEME_MOOD_CALM,          /* 平静 */
  MEME_MOOD_CURIOUS,       /* 好奇 */
  MEME_MOOD_BORED,         /* 无聊 */
  MEME_MOOD_TIRED,         /* 疲惫犯困 */
  MEME_MOOD_IRRITATED,     /* 烦躁 */
  MEME_MOOD_GLOOMY,        /* 低落 */
  MEME_MOOD__COUNT
} meme_mood_t;

/** 标签位。**封闭集合** —— 加标签必须改这里，于是"写错标签"编译不过。 */
typedef enum {
  MEME_TAG_FUNNY    = 1u << 0,   /* 搞笑 */
  MEME_TAG_CUTE     = 1u << 1,   /* 可爱 */
  MEME_TAG_CHEER    = 1u << 2,   /* 打气 */
  MEME_TAG_COMFORT  = 1u << 3,   /* 安慰 */
  MEME_TAG_TEASE    = 1u << 4,   /* 调侃 */
  MEME_TAG_QUESTION = 1u << 5,   /* 疑惑 */
  MEME_TAG_SLEEPY   = 1u << 6,   /* 困 */
  MEME_TAG_ANGRY    = 1u << 7,   /* 生气 */
  MEME_TAG_LOVE     = 1u << 8,   /* 亲昵 */
  MEME_TAG_TREND    = 1u << 9,   /* 网络热梗（可下载/会过时） */
  MEME_TAG_REPLY    = 1u << 10,  /* 适合回复用户 */
  MEME_TAG_SELF     = 1u << 11,  /* 适合自言自语/白日梦 */
} meme_tag_t;

/** 一条索引项。**只有描述，没有像素。** */
typedef struct {
  const char* id;        /**< 稳定标识（日志/调试/去重用） */
  uint8_t     mood;      /**< 主情绪（`meme_mood_t`） */
  uint16_t    tags;      /**< 标签位掩码 */
  const char* file;      /**< 相对路径（内置或已下载）；本模块**不检查它是否存在** */
  uint8_t     builtin;   /**< 1 = 随固件/出厂卡；0 = 需下载（如热梗） */
  uint8_t     weight;    /**< 首选权重（大者优先；同情绪下用来表达"更贴切"） */
} meme_entry_t;

/** 候选列表。**调用方给缓冲**，本模块不分配 —— 与项目其它纯逻辑模块一致。 */
typedef struct {
  const meme_entry_t** items;
  int cap;
  int count;
} meme_candidates_t;

/** 库里一共多少条。 */
int meme_library_count(void);

/** 取第 i 条（越界返回 nullptr）。 */
const meme_entry_t* meme_library_at(int index);

/** 按 id 查（找不到返回 nullptr）。 */
const meme_entry_t* meme_library_find(const char* id);

/** 情绪名字（与情绪引擎同义；不可用值返回 "?"）。 */
const char* meme_mood_name(meme_mood_t m);

/** 按名字找情绪（DSL 里 AI 写的是 `"mood":"bored"`）。
 * @return 情绪序号，找不到返回 -1
 *
 * ⚠️ **名字表只有这一份**：DSL 编译器与提示词都用它，
 *    不各自维护一张。此前项目已因"两份表各自维护"栽过多次。 */
int meme_mood_from_name(const char* name);

/** 标签名字（`MEME_TAG_*` 的助记名，如 "funny"）。不可用位返回 "?"。 */
const char* meme_tag_name(uint16_t tag_bit);

/**
 * @brief 按名字取标签位。
 *
 * 接受**单名**（"funny" → 一位）或**多位组合**（"funny|cheer"）。
 * 组合写法是为了让"搞笑或打气"这类意图能一次表达 ——
 * 检索语义本来就是"命中任一即可"，所以组合比多次调用更贴合。
 *
 * @return 位掩码；名字不认识返回 0
 */
uint16_t meme_tag_from_name(const char* name);

/** 标签种数（用于枚举与自检）。 */
int meme_tag_count(void);

/** 第 i 个标签位（i 越界返回 0）。 */
uint16_t meme_tag_at(int index);

/**
 * @brief 检索：情绪匹配 **且** 至少命中一个标签。
 *
 * @param mood        想要的情绪
 * @param want_tags   需要的标签位（0 = 不限标签）
 * @param builtin_only 1 = 只要内置的（没网时用）
 * @param out         候选缓冲
 * @return 命中的条数（可能大于 `out->cap`，此时只填前 `cap` 条 —— **调用方据此知道被截断**）
 *
 * 排序：先按**情绪是否精确匹配**，再按 `weight` 降序。
 * ⚠️ 返回"命中总数"而不是"填了几个"：否则调用方无法区分
 *    "只有 3 张"与"有 50 张但缓冲只装得下 3 张"。
 */
int meme_library_query(meme_mood_t mood, uint16_t want_tags, int builtin_only,
                       meme_candidates_t* out);

/**
 * @brief 从候选里**确定性地**挑一条。
 *
 * @param seed 任意种子（设备侧传 tick 或随机数）；**同一个 seed 必得同一条**，
 *             于是"挑中了哪张"在宿主用例里可复现。
 * @return 选中的条目；候选为空返回 nullptr
 */
const meme_entry_t* meme_library_pick(const meme_candidates_t* c, uint32_t seed);

/**
 * @brief 兜底：给定情绪，返回一张**一定存在**的内置图。
 *
 * 为什么必须有兜底：检索可能因为"标签写窄了"而空手，
 * 而"想发张图却一张都发不出来"是用户直接能感觉到的失败。
 * 兜底只依赖情绪，且**只在内置里找** —— 没网也一定有得发。
 * @return 一定非空（库非空时）
 */
const meme_entry_t* meme_library_fallback(meme_mood_t mood);

#ifdef __cplusplus
}
#endif

#endif /* MEME_LIBRARY_H */
