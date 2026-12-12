/**
 * @file pinyin_engine.cpp
 * @brief T9 九宫格 + 26 键物理邻键模糊拼音与音节自动分字引擎
 */

#include "pinyin_engine.h"
#include "cpet_dict_pack_fmt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char* word;
    const char* pinyin;
    const char* digits;
    int32_t     base_freq;
} dict_entry_t;

/* 内置高频汉字与多字词库（所有汉字均已核验存在于 cpet_font_cn_16/20 字库） */
static const dict_entry_t kBuiltinDict[] = {
    /* 核心高频单字 */
    { "猫",     "mao",           "626",           1200 },
    { "人",     "ren",           "736",           1200 },
    { "我",     "wo",            "96",            1180 },
    { "你",     "ni",            "64",            1180 },
    { "好",     "hao",           "426",           1160 },
    { "号",     "hao",           "426",           920  },
    { "是",     "shi",           "744",           1120 },
    { "时",     "shi",           "744",           960  },
    { "的",     "de",            "33",            1140 },
    { "了",     "le",            "53",            1080 },
    { "在",     "zai",           "924",           1060 },
    { "再",     "zai",           "924",           940  },
    { "有",     "you",           "968",           1050 },
    { "不",     "bu",            "28",            1050 },
    { "没",     "mei",           "634",           1000 },
    { "很",     "hen",           "436",           1000 },
    { "都",     "dou",           "368",           990  },
    { "也",     "ye",            "93",            990  },
    { "就",     "jiu",           "548",           990  },
    { "去",     "qu",            "78",            980  },
    { "来",     "lai",           "524",           980  },
    { "到",     "dao",           "326",           980  },
    { "给",     "gei",           "434",           970  },
    { "做",     "zuo",           "986",           970  },
    { "想",     "xiang",         "94264",         990  },
    { "要",     "yao",           "926",           980  },
    { "写",     "xie",           "943",           970  },
    { "看",     "kan",           "526",           960  },
    { "听",     "ting",          "8464",          950  },
    { "说",     "shuo",          "7486",          950  },
    { "吃",     "chi",           "244",           920  },
    { "睡",     "shui",          "7484",          910  },
    { "玩",     "wan",           "926",           900  },
    { "喵",     "miao",          "6426",          1020 },
    { "秒",     "miao",          "6426",          880  },
    { "叫",     "jiao",          "5426",          920  },
    { "小",     "xiao",          "9426",          960  },
    { "大",     "da",            "32",            950  },
    { "黑",     "hei",           "434",           900  },
    { "白",     "bai",           "224",           900  },
    { "今",     "jin",           "546",           940  },
    { "天",     "tian",          "8426",          980  },
    { "明",     "ming",          "6464",          930  },
    { "早",     "zao",           "926",           920  },
    { "晚",     "wan",           "926",           930  },
    { "安",     "an",            "26",            920  },
    { "这",     "zhe",           "943",           980  },
    { "那",     "na",            "62",            960  },
    { "他",     "ta",            "82",            940  },
    { "她",     "ta",            "82",            920  },
    { "吗",     "ma",            "62",            990  },
    { "吧",     "ba",            "22",            970  },
    { "呢",     "ne",            "63",            960  },
    { "呀",     "ya",            "92",            940  },
    { "啊",     "a",             "2",             950  },
    { "个",     "ge",            "43",            970  },
    { "问",     "wen",           "936",           940  },
    { "多",     "duo",           "386",           930  },
    { "少",     "shao",          "7426",          910  },
    { "高",     "gao",           "426",           920  },
    { "快",     "kuai",          "5824",          920  },
    { "慢",     "man",           "626",           890  },
    { "热",     "re",            "73",            890  },
    { "冷",     "leng",          "5364",          890  },
    { "新",     "xin",           "946",           920  },
    { "老",     "lao",           "526",           890  },
    { "对",     "dui",           "384",           940  },
    { "错",     "cuo",           "286",           900  },
    { "可",     "ke",            "53",            940  },
    { "能",     "neng",          "6364",          930  },
    { "会",     "hui",           "484",           950  },
    { "帮",     "bang",          "2264",          960  },
    { "请",     "qing",          "7464",          950  },
    { "开",     "kai",           "524",           940  },
    { "心",     "xin",           "946",           930  },
    { "爱",     "ai",            "24",            930  },
    { "家",     "jia",           "542",           920  },
    { "水",     "shui",          "7484",          910  },
    { "饭",     "fan",           "326",           900  },
    { "番",     "fan",           "326",           860  },
    { "茄",     "qie",           "743",           880  },
    { "钟",     "zhong",         "94664",         920  },
    { "风",     "feng",          "3364",          880  },
    { "雨",     "yu",            "98",            880  },
    { "雪",     "xue",           "983",           870  },
    { "年",     "nian",          "6426",          910  },
    { "月",     "yue",           "983",           910  },
    { "日",     "ri",            "74",            900  },
    { "分",     "fen",           "336",           900  },
    { "中",     "zhong",         "94664",         930  },
    { "一",     "yi",            "94",            980  },
    { "哈",     "ha",            "42",            910  },

    /* 常见宠物名字与称呼 */
    { "煤球",   "mei qiu",       "634748",        1080 },
    { "小黑",   "xiao hei",      "9426434",       1060 },
    { "年糕",   "nian gao",      "6426426",       1050 },
    { "赛博猫", "sai bo mao",    "72426626",      1090 },
    { "名字",   "ming zi",       "646494",        1020 },

    /* 日常问候与高频双字/多字词 */
    { "你好",   "ni hao",        "64426",         1180 },
    { "早上好", "zao shang hao", "92674264426",   1040 },
    { "晚安",   "wan an",        "92626",         1050 },
    { "再见",   "zai jian",      "9245426",       1020 },
    { "开心",   "kai xin",       "524946",        1030 },
    { "喜欢",   "xi huan",       "944826",        1040 },
    { "今天",   "jin tian",      "5468426",       1060 },
    { "明天",   "ming tian",     "64648426",      1030 },
    { "昨天",   "zuo tian",      "9868426",       1000 },
    { "现在",   "xian zai",      "9426924",       1030 },
    { "时候",   "shi hou",       "744468",        1000 },
    { "时间",   "shi jian",      "7445426",       1020 },
    { "什么",   "shen me",       "743663",        1040 },
    { "怎么",   "zen me",        "93663",         1020 },
    { "可以",   "ke yi",         "5394",          1030 },
    { "没有",   "mei you",       "634968",        1030 },
    { "不是",   "bu shi",        "28744",         1010 },
    { "知道",   "zhi dao",       "944326",        1010 },
    { "觉得",   "jue de",        "58333",         990  },
    { "我们",   "wo men",        "96636",         1040 },
    { "你们",   "ni men",        "64636",         1000 },
    { "谢谢",   "xie xie",       "943943",        1030 },
    { "请问",   "qing wen",      "7464936",       990  },
    { "陪伴",   "pei ban",       "734226",        1000 },
    { "聊天",   "liao tian",     "54268426",      1000 },
    { "吃饭",   "chi fan",       "244326",        980  },
    { "喝水",   "he shui",       "437484",        970  },
    { "睡觉",   "shui jiao",     "74845426",      980  },
    { "白日梦", "bai ri meng",   "224746364",     980  },
    { "一起",   "yi qi",         "9474",          990  },
    { "加油",   "jia you",       "542968",        990  },
    { "哈哈",   "ha ha",         "4242",          980  },

    /* AI 自编程与硬件技能高频词 */
    { "帮我",   "bang wo",       "226496",        1080 },
    { "番茄钟", "fan qie zhong", "32674394664",   1120 },
    { "倒计时", "dao ji shi",    "32654744",      1100 },
    { "计时器", "ji shi qi",     "5474474",       1050 },
    { "计步器", "ji bu qi",      "542874",        1050 },
    { "提醒",   "ti xing",       "849464",        1040 },
    { "闹钟",   "nao zhong",     "62694664",      1030 },
    { "温度",   "wen du",        "93638",         1020 },
    { "天气",   "tian qi",       "842674",        1040 },
    { "音乐",   "yin yue",       "946983",        1030 },
    { "灯光",   "deng guang",    "336448264",     990  },
    { "手电筒", "shou dian tong","746834268664",  980  },
    { "震动",   "zhen dong",     "94363664",      960  },
    { "程序",   "cheng xu",      "2436498",       980  },
    { "功能",   "gong neng",     "46646364",      980  },
    { "技能",   "ji neng",       "546364",        1000 },
    { "故事",   "gu shi",        "48744",         990  },
    { "设置",   "she zhi",       "743944",        990  },
    { "壁纸",   "bi zhi",        "24944",         980  },
    { "音量",   "yin liang",     "94654264",      980  },
    { "亮度",   "liang du",      "5426438",       970  },
    { "电池",   "dian chi",      "3426244",       980  },
    { "回复",   "hui fu",        "48438",         960  },
    { "发送",   "fa song",       "327664",        960  },
    { "记忆",   "ji yi",         "5494",          970  }
};

/* 标准汉语拼音有效音节表（字典序排列，供二分查找与音节切分 DP） */
static const char* const kValidSyllables[] = {
    "a","ai","an","ang","ao",
    "ba","bai","ban","bang","bao","bei","ben","beng","bi","bian","biao","bie","bin","bing","bo","bu",
    "ca","cai","can","cang","cao","ce","cen","ceng","cha","chai","chan","chang","chao","che","chen","cheng","chi","chong","chou","chu","chua","chuai","chuan","chuang","chui","chun","chuo","ci","cong","cou","cu","cuan","cui","cun","cuo",
    "da","dai","dan","dang","dao","de","dei","den","deng","di","dia","dian","diao","die","ding","diu","dong","dou","du","duan","dui","dun","duo",
    "e","ei","en","eng","er",
    "fa","fan","fang","fei","fen","feng","fo","fou","fu",
    "ga","gai","gan","gang","gao","ge","gei","gen","geng","gong","gou","gu","gua","guai","guan","guang","gui","gun","guo",
    "ha","hai","han","hang","hao","he","hei","hen","heng","hong","hou","hu","hua","huai","huan","huang","hui","hun","huo",
    "ji","jia","jian","jiang","jiao","jie","jin","jing","jiong","jiu","ju","juan","jue","jun",
    "ka","kai","kan","kang","kao","ke","ken","keng","kong","kou","ku","kua","kuai","kuan","kuang","kui","kun","kuo",
    "la","lai","lan","lang","lao","le","lei","leng","li","lia","lian","liang","liao","lie","lin","ling","liu","long","lou","lu","luan","lue","lun","luo","lv",
    "ma","mai","man","mang","mao","me","mei","men","meng","mi","mian","miao","mie","min","ming","miu","mo","mou","mu",
    "na","nai","nan","nang","nao","ne","nei","nen","neng","ni","nian","niang","niao","nie","nin","ning","niu","nong","nou","nu","nuan","nue","nun","nuo","nv",
    "o","ou",
    "pa","pai","pan","pang","pao","pei","pen","peng","pi","pian","piao","pie","pin","ping","po","pou","pu",
    "qi","qia","qian","qiang","qiao","qie","qin","qing","qiong","qiu","qu","quan","que","qun",
    "ran","rang","rao","re","ren","reng","ri","rong","rou","ru","rua","ruan","rui","run","ruo",
    "sa","sai","san","sang","sao","se","sen","seng","sha","shai","shan","shang","shao","she","shei","shen","sheng","shi","shou","shu","shua","shuai","shuan","shuang","shui","shun","shuo","si","song","sou","su","suan","sui","sun","suo",
    "ta","tai","tan","tang","tao","te","teng","ti","tian","tiao","tie","ting","tong","tou","tu","tuan","tui","tun","tuo",
    "wa","wai","wan","wang","wei","wen","weng","wo","wu",
    "xi","xia","xian","xiang","xiao","xie","xin","xing","xiong","xiu","xu","xuan","xue","xun",
    "ya","yan","yang","yao","ye","yi","yin","ying","yo","yong","you","yu","yuan","yue","yun",
    "za","zai","zan","zang","zao","ze","zei","zen","zeng","zha","zhai","zhan","zhang","zhao","zhe","zhei","zhen","zheng","zhi","zhong","zhou","zhu","zhua","zhuai","zhuan","zhuang","zhui","zhun","zhuo","zi","zong","zou","zu","zuan","zui","zun","zuo"
};

/* 用户动态自学习加分表 */
typedef struct {
    char    word[PINYIN_WORD_MAX];
    int32_t bonus;
} user_boost_t;

static user_boost_t s_boosts[24];
static size_t       s_boost_cnt = 0;

/* 外部 mmap dict 分区 (CPPY v1) 只读视图：零额外堆内存，未挂载时静默退回 kBuiltinDict */
static const uint8_t*       s_cppy_base    = nullptr;
static size_t               s_cppy_bytes   = 0;
static const cppy_header_t* s_cppy_hdr     = nullptr;
static const cppy_entry_t*  s_cppy_entries = nullptr;

static uint32_t cppy_crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

/* QWERTY 物理相邻键表（完全对齐 local_edge_typist.py） */
static const char* const kQwertyAdj[26] = {
    "qwszx",    /* a */
    "ghvn",     /* b */
    "dfxv",     /* c */
    "ersfxcv",  /* d */
    "wrsdf",    /* e */
    "rtdgcvb",  /* f */
    "tyfhvbn",  /* g */
    "yugjbnm",  /* h */
    "uojkl",    /* i */
    "uihknm",   /* j */
    "iojlm",    /* k */
    "opk",      /* l */
    "jkn",      /* m */
    "hjbm",     /* n */
    "ipkl",     /* o */
    "ol",       /* p */
    "was",      /* q */
    "etdfg",    /* r */
    "weadzxc",  /* s */
    "ryfgh",    /* t */
    "yihjk",    /* u */
    "fgcb",     /* v */
    "qeasd",    /* w */
    "sdzc",     /* x */
    "tughj",    /* y */
    "asx"       /* z */
};

static int kb_char_distance(char c1, char c2) {
    if (c1 >= 'A' && c1 <= 'Z') c1 = (char)(c1 - 'A' + 'a');
    if (c2 >= 'A' && c2 <= 'Z') c2 = (char)(c2 - 'A' + 'a');
    if (c1 == c2) return 0;
    if (c1 >= 'a' && c1 <= 'z' && c2 >= 'a' && c2 <= 'z') {
        if (strchr(kQwertyAdj[c1 - 'a'], c2) != NULL) return 1;
    }
    return 3;
}

static int kb_fuzzy_distance(const char* a, size_t m, const char* b, size_t n) {
    if (m > PINYIN_DIGITS_MAX) m = PINYIN_DIGITS_MAX;
    if (n > PINYIN_DIGITS_MAX) n = PINYIN_DIGITS_MAX;
    int dp[2][PINYIN_DIGITS_MAX + 1];
    for (size_t j = 0; j <= n; ++j) dp[0][j] = (int)(j * 2u);
    for (size_t i = 1; i <= m; ++i) {
        const size_t cur = i & 1u;
        const size_t prv = cur ^ 1u;
        dp[cur][0] = (int)(i * 2u);
        for (size_t j = 1; j <= n; ++j) {
            const int sub = dp[prv][j - 1] + kb_char_distance(a[i - 1], b[j - 1]);
            const int del = dp[prv][j] + 2;
            const int ins = dp[cur][j - 1] + 2;
            int best = sub;
            if (del < best) best = del;
            if (ins < best) best = ins;
            dp[cur][j] = best;
        }
    }
    return dp[m & 1u][n];
}

static bool is_valid_syllable(const char* s, size_t len) {
    if (!s || len == 0 || len > 6) return false;
    char tmp[8];
    memcpy(tmp, s, len);
    tmp[len] = '\0';
    int lo = 0;
    int hi = (int)(sizeof(kValidSyllables) / sizeof(kValidSyllables[0])) - 1;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        const int cmp = strcmp(tmp, kValidSyllables[mid]);
        if (cmp == 0) return true;
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return false;
}

static bool has_neighbor_syllable_same_len(const char* s, size_t len) {
    if (!s || len < 2 || len > 6) return false;
    const size_t n = sizeof(kValidSyllables) / sizeof(kValidSyllables[0]);
    for (size_t i = 0; i < n; ++i) {
        const char* cand = kValidSyllables[i];
        if (strlen(cand) != len) continue;
        int d = 0;
        for (size_t k = 0; k < len; ++k) {
            d += kb_char_distance(s[k], cand[k]);
            if (d > 1) break;
        }
        if (d == 1) return true;
    }
    return false;
}

static size_t compact_alpha_lower(const char* src, char* dst, size_t cap) {
    if (!src || !dst || cap == 0) return 0;
    size_t w = 0;
    for (size_t i = 0; src[i] != '\0' && w + 1 < cap; ++i) {
        char c = src[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c >= 'a' && c <= 'z') {
            dst[w++] = c;
        }
    }
    dst[w] = '\0';
    return w;
}

char pinyin_char_to_t9(char c) {
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c < 'a' || c > 'z') return 0;
    static const char kMap[26] = {
        '2','2','2',      /* a b c */
        '3','3','3',      /* d e f */
        '4','4','4',      /* g h i */
        '5','5','5',      /* j k l */
        '6','6','6',      /* m n o */
        '7','7','7','7',  /* p q r s */
        '8','8','8',      /* t u v */
        '9','9','9','9'   /* w x y z */
    };
    return kMap[c - 'a'];
}

bool pinyin_str_to_t9(const char* pinyin, char* out_digits, size_t cap) {
    if (!pinyin || !out_digits || cap == 0) return false;
    size_t w = 0;
    for (size_t i = 0; pinyin[i] != '\0'; i++) {
        char d = pinyin_char_to_t9(pinyin[i]);
        if (d != 0) {
            if (w + 1 >= cap) {
                out_digits[w] = '\0';
                return false;
            }
            out_digits[w++] = d;
        }
    }
    out_digits[w] = '\0';
    return w > 0;
}

void pinyin_engine_reset(void) {
    memset(s_boosts, 0, sizeof(s_boosts));
    s_boost_cnt = 0;
}

bool pinyin_engine_mount_blob(const void* data, size_t len) {
    if (!data || len == 0u) {
        s_cppy_base = nullptr;
        s_cppy_bytes = 0;
        s_cppy_hdr = nullptr;
        s_cppy_entries = nullptr;
        return false;
    }
    if (len < sizeof(cppy_header_t)) {
        return false;
    }
    const uint8_t* base = (const uint8_t*)data;
    const cppy_header_t* hdr = (const cppy_header_t*)data;
    if (hdr->magic != CPPY_MAGIC || hdr->version != CPPY_VERSION) {
        return false;
    }
    if (hdr->total_bytes < sizeof(cppy_header_t) ||
        hdr->total_bytes > len ||
        hdr->total_bytes > CPPY_MAX_PART_SZ) {
        return false;
    }
    if ((hdr->entries_off & 3u) != 0u ||
        (hdr->str_pool_off & 3u) != 0u ||
        hdr->entries_off < sizeof(cppy_header_t) ||
        hdr->entries_off > hdr->str_pool_off ||
        hdr->str_pool_off > hdr->total_bytes) {
        return false;
    }
    if ((uint64_t)hdr->entry_count * sizeof(cppy_entry_t) >
        (uint64_t)(hdr->str_pool_off - hdr->entries_off)) {
        return false;
    }
    for (int b = 0; b < 26; ++b) {
        if ((uint32_t)hdr->buckets[b].start_idx + (uint32_t)hdr->buckets[b].count >
            hdr->entry_count) {
            return false;
        }
    }

    const uint32_t calc_crc = cppy_crc32(base + hdr->entries_off,
                                         hdr->total_bytes - hdr->entries_off);
    if (calc_crc != hdr->crc32) {
        return false;
    }

    const cppy_entry_t* entries = (const cppy_entry_t*)(base + hdr->entries_off);
    for (uint32_t i = 0; i < hdr->entry_count; ++i) {
        const cppy_entry_t* ce = &entries[i];
        if (ce->py_len == 0u || ce->py_len >= PINYIN_DIGITS_MAX ||
            ce->py_off < hdr->str_pool_off || ce->py_off >= hdr->total_bytes ||
            ce->py_len >= (hdr->total_bytes - ce->py_off) ||
            base[ce->py_off + ce->py_len] != '\0' ||
            ce->word_off < hdr->str_pool_off || ce->word_off >= hdr->total_bytes) {
            return false;
        }
        const size_t wrem = hdr->total_bytes - ce->word_off;
        const size_t wcap = (wrem < PINYIN_WORD_MAX) ? wrem : PINYIN_WORD_MAX;
        if (memchr(base + ce->word_off, '\0', wcap) == nullptr) {
            return false;
        }
    }

    s_cppy_base = base;
    s_cppy_bytes = hdr->total_bytes;
    s_cppy_hdr = hdr;
    s_cppy_entries = entries;
    return true;
}

bool pinyin_engine_has_ext_dict(void) {
    return s_cppy_entries != nullptr && s_cppy_hdr != nullptr;
}

size_t pinyin_engine_ext_dict_count(void) {
    return (s_cppy_hdr && s_cppy_entries) ? (size_t)s_cppy_hdr->entry_count : 0u;
}

static int32_t get_user_bonus(const char* word) {
    for (size_t i = 0; i < s_boost_cnt; i++) {
        if (strcmp(s_boosts[i].word, word) == 0) {
            return s_boosts[i].bonus;
        }
    }
    return 0;
}

void pinyin_engine_boost_word(const char* word) {
    if (!word || word[0] == '\0') return;
    for (size_t i = 0; i < s_boost_cnt; i++) {
        if (strcmp(s_boosts[i].word, word) == 0) {
            s_boosts[i].bonus += 250;
            return;
        }
    }
    if (s_boost_cnt < sizeof(s_boosts) / sizeof(s_boosts[0])) {
        snprintf(s_boosts[s_boost_cnt].word, PINYIN_WORD_MAX, "%s", word);
        s_boosts[s_boost_cnt].bonus = 250;
        s_boost_cnt++;
    }
}

static void insert_candidate(pinyin_result_t* out, const char* word, const char* py,
                             uint8_t matched_digits, uint8_t matched_chars, int32_t score) {
    for (size_t i = 0; i < out->count; i++) {
        if (strcmp(out->items[i].word, word) == 0) {
            if (score > out->items[i].score) {
                out->items[i].score = score;
                out->items[i].matched_digits = matched_digits;
                out->items[i].matched_chars  = matched_chars;
                if (py && py[0]) {
                    snprintf(out->items[i].pinyin, PINYIN_WORD_MAX, "%s", py);
                }
                while (i > 0 && out->items[i - 1].score < out->items[i].score) {
                    pinyin_candidate_t tmp = out->items[i - 1];
                    out->items[i - 1] = out->items[i];
                    out->items[i] = tmp;
                    --i;
                }
            }
            return;
        }
    }
    size_t pos = out->count;
    if (pos < PINYIN_MAX_CANDIDATES) {
        out->count++;
    } else if (score <= out->items[PINYIN_MAX_CANDIDATES - 1].score) {
        return;
    } else {
        pos = PINYIN_MAX_CANDIDATES - 1;
    }
    while (pos > 0 && out->items[pos - 1].score < score) {
        out->items[pos] = out->items[pos - 1];
        pos--;
    }
    snprintf(out->items[pos].word, PINYIN_WORD_MAX, "%s", word);
    snprintf(out->items[pos].pinyin, PINYIN_WORD_MAX, "%s", py ? py : "");
    out->items[pos].matched_digits = matched_digits;
    out->items[pos].matched_chars  = matched_chars;
    out->items[pos].score = score;
}

size_t pinyin_engine_segment(const char* raw_alpha, char* out_seg, size_t cap) {
    if (out_seg && cap > 0) out_seg[0] = '\0';
    if (!raw_alpha || !raw_alpha[0]) return 0;

    char clean[PINYIN_DIGITS_MAX + 1];
    const size_t n = compact_alpha_lower(raw_alpha, clean, sizeof(clean));
    if (n == 0) return 0;

    /* 最小代价音节切分 DP：有效音节代价 5，邻键单字错拼音节代价 25，末尾未完成前缀代价 15，未知单字符代价 60 */
    int cost[PINYIN_DIGITS_MAX + 1];
    int next_pos[PINYIN_DIGITS_MAX + 1];
    for (size_t i = 0; i <= n; ++i) {
        cost[i] = 1000000;
        next_pos[i] = -1;
    }
    cost[n] = 0;

    for (int i = (int)n - 1; i >= 0; --i) {
        const size_t rem = n - (size_t)i;
        const size_t max_len = (rem < 6u) ? rem : 6u;
        for (size_t l = max_len; l >= 1; --l) {
            int step_cost = 60;
            if (is_valid_syllable(clean + i, l)) {
                step_cost = 5;
            } else if ((size_t)i + l == n && l >= 1 && l <= 5) {
                /* 尾部允许正在输入中的前缀（如 "zh" / "ch" / "sh"）或邻键误触音节 */
                bool prefix_ok = false;
                const size_t sc = sizeof(kValidSyllables) / sizeof(kValidSyllables[0]);
                for (size_t si = 0; si < sc; ++si) {
                    if (strncmp(kValidSyllables[si], clean + i, l) == 0) {
                        prefix_ok = true;
                        break;
                    }
                }
                if (prefix_ok) {
                    step_cost = 12;
                } else if (has_neighbor_syllable_same_len(clean + i, l)) {
                    step_cost = 25;
                }
            } else if (l >= 2 && has_neighbor_syllable_same_len(clean + i, l)) {
                step_cost = 25;
            }
            if (l > 1 || step_cost < 60) {
                const int cand = step_cost + cost[i + (int)l];
                if (cand < cost[i]) {
                    cost[i] = cand;
                    next_pos[i] = i + (int)l;
                }
            }
            if (l == 1) break;
        }
        if (next_pos[i] < 0) {
            cost[i] = 60 + cost[i + 1];
            next_pos[i] = i + 1;
        }
    }

    size_t seg_count = 0;
    size_t w = 0;
    int idx = 0;
    while (idx < (int)n) {
        const int nxt = (next_pos[idx] > idx) ? next_pos[idx] : (idx + 1);
        if (seg_count > 0 && out_seg && w + 1 < cap) {
            out_seg[w++] = '\'';
        }
        for (int k = idx; k < nxt && out_seg && w + 1 < cap; ++k) {
            out_seg[w++] = clean[k];
        }
        ++seg_count;
        idx = nxt;
    }
    if (out_seg && cap > 0) out_seg[w] = '\0';
    return seg_count;
}

static void eval_alpha_entry(pinyin_result_t* out, const char* clean, size_t len,
                             const char* word, const char* disp_pinyin,
                             const char* ep, size_t m, uint8_t dlen,
                             int32_t base_freq, bool allow_prefix) {
    if (m == 0) return;

    const int32_t bonus = get_user_bonus(word);

    if (allow_prefix && m == len && strcmp(ep, clean) == 0) {
        /* 1. 完整精确匹配 */
        insert_candidate(out, word, disp_pinyin, dlen, (uint8_t)len,
                         base_freq + 8000 + (int32_t)(len * 150) + bonus);
    } else if (allow_prefix && m > len && strncmp(ep, clean, len) == 0) {
        /* 2. 词条前缀精确匹配 */
        const int32_t penalty = (int32_t)((m - len) * 35);
        insert_candidate(out, word, disp_pinyin, dlen, (uint8_t)len,
                         base_freq + 4500 - penalty + bonus);
    } else if (allow_prefix && len > m && strncmp(clean, ep, m) == 0) {
        /* 3. 首音节/首词精确匹配（供选单字仅消耗前缀音节，如 nihao 选“你”剩 hao） */
        insert_candidate(out, word, disp_pinyin, dlen, (uint8_t)m,
                         base_freq + 2600 + (int32_t)(m * 120) + bonus);
    } else {
        /* 4. 真·26 键物理邻键加权编辑距离模糊匹配（先做长度剪枝降低 CPU 开销） */
        const int max_dist = (len <= 3) ? 1 : ((len <= 7) ? 2 : 3);
        const int len_diff = (len > m) ? (int)(len - m) : (int)(m - len);
        if (len_diff * 2 <= max_dist) {
            const int dist = kb_fuzzy_distance(clean, len, ep, m);
            if (dist > 0 && dist <= max_dist && (dist * 2) <= (int)(len * 3)) {
                const int32_t sc = base_freq + 6500 - dist * 1500 - len_diff * 300 + bonus;
                insert_candidate(out, word, disp_pinyin, dlen, (uint8_t)len, sc);
                return;
            }
        }
        if (len > m && m >= 2) {
            const int pre_dist = kb_fuzzy_distance(clean, m, ep, m);
            if (pre_dist == 1) {
                insert_candidate(out, word, disp_pinyin, dlen, (uint8_t)m,
                                 base_freq + 1200 + (int32_t)(m * 80) + bonus);
            }
        }
    }
}

size_t pinyin_engine_query_alpha(const char* raw_alpha, pinyin_result_t* out,
                                 char* out_seg, size_t seg_cap) {
    if (out_seg && seg_cap > 0) out_seg[0] = '\0';
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!raw_alpha || !raw_alpha[0]) return 0;

    char clean[PINYIN_DIGITS_MAX + 1];
    const size_t len = compact_alpha_lower(raw_alpha, clean, sizeof(clean));
    if (len == 0) return 0;

    if (out_seg && seg_cap > 0) {
        (void)pinyin_engine_segment(clean, out_seg, seg_cap);
    }

    const size_t dict_n = sizeof(kBuiltinDict) / sizeof(kBuiltinDict[0]);
    for (size_t i = 0; i < dict_n; ++i) {
        const dict_entry_t* e = &kBuiltinDict[i];
        char ep[PINYIN_WORD_MAX];
        const size_t m = compact_alpha_lower(e->pinyin, ep, sizeof(ep));
        if (m == 0) continue;
        eval_alpha_entry(out, clean, len, e->word, e->pinyin, ep, m,
                         (uint8_t)strlen(e->digits), e->base_freq, true);
    }

    /* 融合外部 mmap CPPY 大词表：仅扫 clean[0] 及其 QWERTY 邻键桶（共 4~8 个桶），零堆内存 */
    if (s_cppy_entries && s_cppy_hdr && clean[0] >= 'a' && clean[0] <= 'z') {
        char buckets[8];
        size_t nb = 0;
        buckets[nb++] = clean[0];
        const char* adj = kQwertyAdj[clean[0] - 'a'];
        for (size_t a = 0; adj[a] != '\0' && nb < sizeof(buckets); ++a) {
            buckets[nb++] = adj[a];
        }

        for (size_t bi = 0; bi < nb; ++bi) {
            const char bch = buckets[bi];
            if (bch < 'a' || bch > 'z') continue;
            const cppy_bucket_t* bk = &s_cppy_hdr->buckets[bch - 'a'];
            const uint32_t start = bk->start_idx;
            const uint32_t cnt = bk->count;
            const bool same_head = (bch == clean[0]);

            for (uint32_t idx = 0; idx < cnt; ++idx) {
                const cppy_entry_t* ce = &s_cppy_entries[start + idx];
                const char* ep = (const char*)(s_cppy_base + ce->py_off);
                const size_t m = (size_t)ce->py_len;
                const char* word = (const char*)(s_cppy_base + ce->word_off);

                char disp_py[PINYIN_WORD_MAX];
                if (ce->split_pos > 0u && ce->split_pos < m && (m + 2u) <= sizeof(disp_py)) {
                    memcpy(disp_py, ep, ce->split_pos);
                    disp_py[ce->split_pos] = ' ';
                    memcpy(disp_py + ce->split_pos + 1u, ep + ce->split_pos, m - ce->split_pos);
                    disp_py[m + 1u] = '\0';
                } else {
                    snprintf(disp_py, sizeof(disp_py), "%s", ep);
                }

                eval_alpha_entry(out, clean, len, word, disp_py, ep, m,
                                 (uint8_t)m, (int32_t)ce->freq, same_head);
            }
        }
    }
    return out->count;
}

size_t pinyin_engine_query(const char* digits, pinyin_result_t* out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!digits || digits[0] == '\0') return 0;

    size_t dlen = strlen(digits);
    for (size_t i = 0; i < dlen; i++) {
        if (digits[i] < '2' || digits[i] > '9') return 0;
    }

    const size_t dict_n = sizeof(kBuiltinDict) / sizeof(kBuiltinDict[0]);
    for (size_t i = 0; i < dict_n; i++) {
        const dict_entry_t* e = &kBuiltinDict[i];
        size_t elen = strlen(e->digits);
        size_t clen = strlen(e->pinyin);
        int32_t bonus = get_user_bonus(e->word);

        if (elen == dlen && strcmp(e->digits, digits) == 0) {
            insert_candidate(out, e->word, e->pinyin, (uint8_t)dlen, (uint8_t)clen,
                             e->base_freq + 2000 + (int32_t)(dlen * 100) + bonus);
        } else if (elen > dlen && strncmp(e->digits, digits, dlen) == 0) {
            int32_t penalty = (int32_t)((elen - dlen) * 40);
            insert_candidate(out, e->word, e->pinyin, (uint8_t)dlen, (uint8_t)dlen,
                             e->base_freq + 800 - penalty + bonus);
        } else if (elen < dlen && strncmp(digits, e->digits, elen) == 0) {
            insert_candidate(out, e->word, e->pinyin, (uint8_t)elen, (uint8_t)elen,
                             e->base_freq + (int32_t)(elen * 120) + bonus);
        }
    }
    return out->count;
}

size_t pinyin_engine_predict_next(const char* prev_word, pinyin_result_t* out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!prev_word || prev_word[0] == '\0') return 0;

    typedef struct { const char* prev; const char* next; const char* py; int32_t sc; } bigram_t;
    static const bigram_t kBigrams[] = {
        { "你",   "好",     "hao",           1200 },
        { "你",   "叫什么", "jiao shen me",  1100 },
        { "我",   "是人",   "shi ren",       1200 },
        { "我",   "想写",   "xiang xie",     1150 },
        { "帮我", "写个",   "xie ge",        1200 },
        { "帮我", "番茄钟", "fan qie zhong", 1180 },
        { "帮我", "倒计时", "dao ji shi",    1150 },
        { "猫",   "你好",   "ni hao",        1180 },
        { "人",   "在吗",   "zai ma",        1150 },
    };
    for (size_t i = 0; i < sizeof(kBigrams) / sizeof(kBigrams[0]); i++) {
        if (strcmp(kBigrams[i].prev, prev_word) == 0) {
            insert_candidate(out, kBigrams[i].next, kBigrams[i].py, 0, 0, kBigrams[i].sc);
        }
    }
    return out->count;
}

bool pinyin_engine_build_ai_guess_prompt(const char* committed_prefix,
                                         const char* raw_t9_digits,
                                         char* out_prompt, size_t cap) {
    if (!raw_t9_digits || raw_t9_digits[0] == '\0' || !out_prompt || cap < 64) {
        return false;
    }
    for (size_t i = 0; raw_t9_digits[i] != '\0'; i++) {
        if (raw_t9_digits[i] < '2' || raw_t9_digits[i] > '9') return false;
    }
    const char* pre = (committed_prefix && committed_prefix[0]) ? committed_prefix : "(无)";
    int n = snprintf(out_prompt, cap,
                     "用户正在 1.8 寸小屏九宫格 T9 键盘上盲打拼音。"
                     "已确认上文：%s；待解码 T9 数字串：%s "
                     "(2=abc,3=def,4=ghi,5=jkl,6=mno,7=pqrs,8=tuv,9=wxyz)。"
                     "请仅输出最符合语境的一句完整中文，不要任何解释。",
                     pre, raw_t9_digits);
    return (n > 0 && (size_t)n < cap);
}
