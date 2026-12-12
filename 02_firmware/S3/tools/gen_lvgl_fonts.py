#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_lvgl_fonts.py -- CyberPet LVGL 8.4 4bpp anti-aliased Chinese font generator.

Scans all .c/.cpp/.h under:
  - 02_firmware/S3/main/ (excluding main/ui_lvgl/fonts/)
  - 02_firmware/S3/components/cpet_app/
  - 02_firmware/S3/tools/lvgl_sim/sim_main.c

Merges ASCII (0x20..0x7E), common CJK/fullwidth punctuation, and curated
modern Simplified Chinese character pools, then generates:
  - 02_firmware/S3/main/ui_lvgl/fonts/cpet_font_cn_16.c  (full ~1800-2000 glyphs)
  - 02_firmware/S3/main/ui_lvgl/fonts/cpet_font_cn_20.c  (full ~1800-2000 glyphs)
  - 02_firmware/S3/main/ui_lvgl/fonts/cpet_font_cn_26.c  (project-scanned + core ~600 glyphs)
"""

import os
import re
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT_DIR = Path(__file__).resolve().parents[1]  # 02_firmware/S3
MAIN_DIR = ROOT_DIR / "main"
CPET_APP_DIR = ROOT_DIR / "components" / "cpet_app"
UI_DIR = MAIN_DIR / "ui_lvgl"
FONTS_OUT_DIR = UI_DIR / "fonts"
SIM_FILE = ROOT_DIR / "tools" / "lvgl_sim" / "sim_main.c"

FONT_REGULAR = r"C:\Windows\Fonts\msyh.ttc"
FONT_BOLD = r"C:\Windows\Fonts\msyhbd.ttc"
FONT_FALLBACK = r"C:\Windows\Fonts\simhei.ttf"

# Core ~600 Simplified Chinese characters for large 26px title/headline font
# (merged with all project-scanned characters to guarantee 0 missing glyphs)
CORE_CN_CHARS = (
    "的一是在不了有和人这中大为上个国我以要他时来用们生到作地于出就分对成会可主发年动同工也能下过子说产种面而方后多定行学法所民得经十三之进着等部度家电力里如水化高自二理起小物现实加量都两体制机当使点从业本去把性好应开它合还因由其些然前外天政四日那社义事平形相全表间样与关各重新线内数正心反你明看原又么利比或但质气第向道命此变条只没结解问意建月公无系军很情者最立代想已通并提直题党程展五果料象员革位入常文总次品式活设及管特件长求老头基资边流路级少图山统接知较将组见计别她手角期根论运农指几九区强放决西被干做必战先回则任取据处队南给色光门即保治北造百规热领七海口东导器压志世金增争济阶油思术极交受联什认六共权收证改清己美再采转更单风切打白教速花带安场身车例真务具万每目至达走积示议声报斗完类八离华名确才科张信马节话米整空元况今集温传土许步群广石记需段研界拉林律叫且究观越织装影算低持音众书布复容儿须际商非验连断深难近矿千周委素技备半办青省列习响约支般史感劳便团往酸历市克何除消构府称太准精值号率族维划选标写存候毛亲快效斯院查江型眼王按格养易置派层片始却专状育厂京识适属圆包火住调满县局照参红细引听该铁价严"
    "欢猫宠友乐音歌单曲暂停播放上下首音量缓冲蓝牙耳机连接已未电量充电状态系统设置密码锁屏息屏壁纸深空星海极光动态立即开启关闭安全退出重启挂载电脑传输数据线请勿拔掉版本架构核心外置传感器装配编号可用空间网络在线离线热点扫码绑定随身伙伴自习专注番茄钟倒计时提醒单词闪卡防睡闹钟早八心情愉悦活力精力充沛晴天稻香起风海阔夜空最亮"
    "欢迎早安午安晚安你好谢谢再见休息学习工作完成开始继续停止重试取消确认删除保存新建编辑查看详情更多全部成功失败异常警告提示帮助关于版本更新检查"
    "今天明天昨天上午中午下午晚上现在时间日期星期天气阴晴雨雪风冷暖热开心难过累困饿吃喝睡聊话"
)

# Expanded ~1,650 highest-frequency modern Simplified Chinese characters for 16px/20px UI & AI chat
COMMON_CN_CHARS = (
    CORE_CN_CHARS
    # 高频口语/语气/称谓/动作/日常互动
    + "您咱谁啥哪吧呢啊哦嗯哈呀嘛哇啦唉哟喂嘿嗨呗"
    + "爸妈爹娘爷奶叔伯姑姨舅哥姐弟妹兄嫂侄孙夫妻婆媳娃宝"
    + "拉撒醒躺坐蹲跳跑爬飞游逛买购卖借还送收拿取背抱牵推抬扛搬扔捡拾摸碰敲拍擦洗刷扫抹倒装填盛"
    + "穿戴脱换试晾晒叠缝补织剪贴粘拆修坏破碎裂漏落"
    + "讲谈聊答复告诉通知商量讨论争吵劝哄骗夸赞骂"
    + "瞧望盯瞄瞅浏览翻读念抄画涂印刻录拍摄"
    + "闻嗅尝咬嚼吞咽吐吹吸喊叫嚷哭笑闹唱弹演玩耍"
    + "付钱销省攒赚赔贵贱便宜折优惠免退货快递签寄"
    + "晨昏夜刚马立曾正将终突忽偶经总每直永"
    + "哪边旁附近周围远低短粗细厚薄宽窄浅轻软硬干湿滑涩松紧斜弯歪尖钝锐亮暗鲜艳浓淡清浊香臭甜酸苦辣咸"
    + "麻酥脆嫩滑糯粘稀稠饱渴乏疲倦病疼痒痛晕咳喘烧"
    + "感冒炎敏针药输液恢健锻炼健步游球篮足羽乒网棋牌娱影视动漫漫小故谜"
    # 饮食/水果/生活用品/居住/出行
    + "饭菜粥面粉饺包馒饼糕糖巧克"
    + "牛酸豆咖茶汁饮汽啤红酒鸡鸭鹅猪羊鱼虾"
    + "蟹贝蛋肉骨汤锅碗瓢盆筷勺叉刀盘杯壶瓶罐盒袋箱篮桶柜桌椅床"
    + "沙发凳窗帘镜表钥锁伞帽鞋袜衣裤裙套毛羽绒棉袄"
    + "果苹香蕉橘橙梨桃李杏梅樱葡萄瓜草蓝芒菠萝柠"
    + "蔬白萝卜豆番茄黄瓜辣洋葱蒜姜丝冬"
    + "炒煎炸煮蒸炖烤焖拌腌剁削剥泡涮火锅烧烤串冰激凌"
    + "房卧客厨阳卫厕浴楼梯区园"
    + "街十路灯交铁出租高铁火飞轮船自行驾停油航线距厘毫斤克升"
    # 学习/校园/学科/效率
    + "校室馆验操宿食办公年级班同友"
    + "师授练闺蜜哥伙搭档"
    + "语英物化生历地政道德艺体美书劳"
    + "课教本笔纸卷业习"
    + "预复背诵默朗阅写译听演讲辩"
    + "算推导证公理律概义规录析"
    + "考测模期高竞分绩排格满优"
    + "错纠漏补缺进退努加坚专仔粗"
    + "聪笨勤惰拖延划排程标任清卡励罚"
    + "毕升录奖证凭论辩研题实兼简"
    # 情绪/心理/AI陪伴
    + "绪受验兴奋惊盼慰"
    + "傲豪自勇坚乐积温和善体贴耐"
    + "悲泣委屈落沮丧消沉绝孤寂寞聊虚迷茫困"
    + "担怕恐惧紧焦慌烦躁恼郁闷纠结矛盾犹豫悔愧"
    + "抱歉别客欢迎谢感激佩服羡慕嫉妒讨厌"
    + "怒暴躁怨吐嘲讽娇调皮捣乖萌帅漂"
    + "智幽默搞趣呆傻蠢糊涂马虎散踏靠"
    + "陪倾信支鼓安表批督守暖"
    + "梦愿希幻忆怀念牵挂惜尊礼"
    + "秘隐习格脾态念灵创直印遗境"
    # 天气/自然/动植物/时间/节日
    + "候季春夏秋朗沉云乌雷阵暴雹"
    + "霜露雾霾沙尘台狂闪彩阳星银宇宙"
    + "川河湖溪泉瀑布森草漠戈壁岩泥树"
    + "叶芽枝茎瓣实种鸟兽虫兔熊狐狼虎狮龙凤蝴蜂"
    + "末假春元旦清端秋圣跨纪"
    + "秒钟傍拂晓黎深岁"
    # 科技/编程/音频/CyberPet系统
    + "脑屏显触指纹脸识解"
    + "续功耗节休眠醒卡顿畅"
    + "宽带流由网关服端本地存闪"
    + "硬槽口据传载传同备复格删清"
    + "软固驱升补丁卸配参选"
    + "账号登注绑授权限认加解漏防"
    + "脚本函变常数组列字集循判分递"
    + "编链调执报崩修优重验证署"
    + "输打追监指陀螺仪压"
    + "湿麦扬声频旋律奏拍色质混降噪静"
    + "令技插沙桌壁主巡检配架生态智"
    # 补充常用现代汉语高频字（确保常见书面/对话词汇全覆盖）
    + "仍仅代仪企优伦仲似依侧促修倍倒倾假偏偶储充免兜典兼册冒冠冰冲净凑凭击凿删判刷券剩剪"
    + "励势勿匹博占卸历压叉双叠句另叭司右吃各合名后向吗否含吸呆告呼命品哪哲唤唯商喂喇喜喝喵"
    + "嗯嘈嘴噪四困围固圈在场圾址均坊坏坑块坦垃域基堆塞填境墙增墨壁声处复够夹奇奋奏契套好"
    + "妙始委姿威媒字存孤宁守宜审宫宽宿寄密寸射将尔尖尚尝尺尽尾屈居展属岛崩左巨差己巴布希"
    + "带帧帮幅幕干并序库底座康延异弃弄式引张弹强归当录彩影彻彼往径待很律循微必忆忍志忘忙念"
    + "态怎怕思急恒恢息恰悄悦悬惫惯想愈意慢慵憩懂懒戏成截戳戴户扁才扑托执扩扫扬扭扮扰批找承"
    + "技抄把抓投抖抛抢护报抬抽拆拉拍拒拓拔招拜拟拦择括拷拼拿持挂按挑挚挡挺捏捕损换据捷授掉"
    + "掌排探接控推掩描提插握援搞搬搭摄摘摸撑撒撕播擅操擎擦支收改放故效救整斜斥断旁旋既旧早"
    + "易映昨昵晃晒晕普景暂暗暴曲更替最望期末未杂权李材束杰松板构析枚架某染查栈树校核根案桌"
    + "档桶梗械检椒楚概槽模橘次歌止步死残段毫永汉池汰沙沿泄法泡注泼浅测浏淆淘混温渲游湿溃源"
    + "滑滚漂漏演澄激灌灭灵炸点炼烁烦烧焊然煤照熄熟爆爱父片版牙特犯独猎猛猜率玩环珠球理瑕甩"
    + "申画界留略番疑疲疵痛痨癖登盒盖盘目盲盾省真眠眼着睛睡矛矢矩短码砌破硅硬磁神禁私种科秒"
    + "积称移程稍稳稻突窄窗窥立竖端符第筒答策筛签简管箱篡类粗糊糕糟素索紧累繁纠约纯纸终经绑"
    + "绘络绝统继绪续维缀缓编缩缺置署考者耐耗耳聊职联肉背脉脏脑脚脸腰腾致舒舔良芯若英范茄荷"
    + "莫获萌蓝蔽藏虚蜂融螺补裁裂裕裸覆观视览觉角解触言警计讨让议许设访诉诊词译诚询语误请诺"
    + "读谁调谎谢豁象贝负败账货贴赖赛赶起超越趋趟跃距跟跨跳躁身躯轨转轮软轴载较辑输辣辨边达"
    + "过迎返这违连迟述追逃逐递途逻遇遍遗遮避邀邻都醒采释鉴针钝钟钥钩铁链销错键锯镜闪闭问闲"
    + "闸闹阈阔防阳阵阶阻阿陀际降陪陷隔隙障集零需震露静非页顶项顺须预频颗颜额飞饱馈首驱驻验"
    + "骚骤高鸣麦黑默鼓鼠鼻齐齿"
    # 补充高频现代汉语日常词与校园/生活/情感/科技常用字
    + "乎乡亿仇偷凉减刮匙医厅厉吉啡喷噜城堂害察屎巾廊恨拥摇施村枕柔柿栋棕欠浆浑溜澈澡灰烘狗玻珍琴璃碧秀站粒紫绍绿缘舍舞艘荐莓虑虽蛮蝶评谅谱赏辆逼钢铲陌顾"
    + "亏俗剧售塑士奉姻婚孝寿尤幸庆庭弱恋懈挥搏搜敬旅木桥植横橡款渐港炭烈牲牺献玉瓷甚疗疾益瞬碳祈祝祥福秩竟纤肯胜胞胶营衡讯诗费迹铜铝险陶隧雄雕"
    + "危叹吓吻吼哄哑哗哨奥嫌孩宇宙寒寻州幻幼广忧怪恐愁挤摆摊摔撞晓朵杨汤河波洁滴漫潜潮烂烫燃燥狂瓦田男盼砸磨票穷章童竹篮胖肚腿血赢跌迈酷鬼魔"
)

COMMON_SYMBOLS = "°%±µ·×Ω—…！？，。：；“”‘’（）【】《》、+-/×「」『』←→√≤≥①②③④⑤═｜"

# Log/serial-only symbols in ESP_LOG / Serial.printf / pin_map.cpp that are not LVGL UI text
# and are not present in Microsoft YaHei (msyh.ttc).
IGNORED_LOG_SYMBOLS = {
    0x21D2,  # ⇒ (comment/log arrow)
    0x23F8,  # ⏸ (serial_repl log)
    0x23F9,  # ⏹ (serial_repl log)
    0x25B6,  # ▶ (serial_repl log)
    0x26A0,  # ⚠ (ESP_LOG warning)
    0x2705,  # ✅ (ESP_LOG ok)
    0x274C,  # ❌ (ESP_LOG error)
}


def is_cjk_char(oc: int) -> bool:
    return (
        (0x4E00 <= oc <= 0x9FFF)
        or (0x3400 <= oc <= 0x4DBF)
        or (0xF900 <= oc <= 0xFAFF)
    )


def scan_project_codepoints() -> tuple[set[int], set[int]]:
    """Scan all .c/.cpp/.h under main/, components/cpet_app/, and sim_main.c."""
    scan_files: list[Path] = []
    for base_dir in (MAIN_DIR, CPET_APP_DIR):
        if base_dir.exists():
            for p in base_dir.rglob("*"):
                if p.is_file() and p.suffix in (".c", ".cpp", ".h") and "fonts" not in p.parts:
                    scan_files.append(p)
    if SIM_FILE.exists():
        scan_files.append(SIM_FILE)

    scanned_all: set[int] = set()
    scanned_cjk: set[int] = set()

    for fpath in scan_files:
        text = fpath.read_text(encoding="utf-8", errors="ignore")
        for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', text):
            s = m.group(1)
            for ch in s:
                oc = ord(ch)
                if oc < 0x20:
                    continue
                if 0xE000 <= oc <= 0xF8FF:  # LV_SYMBOL_* Private Use Area
                    continue
                if 0xFE00 <= oc <= 0xFE0F:  # Emoji variation selectors
                    continue
                if oc >= 0x10000:  # SMP emojis in serial logs
                    continue
                if oc in IGNORED_LOG_SYMBOLS:
                    continue
                scanned_all.add(oc)
                if is_cjk_char(oc):
                    scanned_cjk.add(oc)

    return scanned_all, scanned_cjk


def build_font_codepoints(scanned_all: set[int], extra_chars: str) -> list[int]:
    cps = set(range(0x20, 0x7F))  # ASCII printable 0x20..0x7E
    cps.update(scanned_all)
    for ch in extra_chars + COMMON_SYMBOLS:
        oc = ord(ch)
        if oc >= 0x20 and not (0xE000 <= oc <= 0xF8FF):
            cps.add(oc)
    return sorted(cps)


def pick_font_path(bold: bool) -> str:
    if bold and os.path.exists(FONT_BOLD):
        return FONT_BOLD
    if os.path.exists(FONT_REGULAR):
        return FONT_REGULAR
    if os.path.exists(FONT_FALLBACK):
        return FONT_FALLBACK
    raise FileNotFoundError("No Windows Chinese TTF/TTC font found!")


def glyph_missing_signature(font: ImageFont.FreeTypeFont) -> bytes:
    mask = font.getmask("\uFFFF", mode="L")
    return bytes(mask)


def render_glyph_4bpp(font: ImageFont.FreeTypeFont, ch: str, missing_sig: bytes):
    """Return (box_w, box_h, ofs_x, ofs_y, adv_w_fp4, packed_bytes) or None if missing."""
    adv_px = font.getlength(ch)
    adv_fp4 = max(0, min(4095, int(round(adv_px * 16.0))))

    if ch == " ":
        return (0, 0, 0, 0, adv_fp4, b"")

    # Check if font actually contains this glyph (for non-ASCII)
    if ord(ch) > 0x7E:
        m = font.getmask(ch, mode="L")
        if len(m) == 0 or bytes(m) == missing_sig:
            return None

    bbox = font.getbbox(ch, anchor="ls")
    if not bbox:
        return (0, 0, 0, 0, adv_fp4, b"")

    left, top, right, bottom = bbox
    box_w = max(0, right - left)
    box_h = max(0, bottom - top)
    if box_w == 0 or box_h == 0:
        return (0, 0, 0, 0, adv_fp4, b"")

    # Clamp to LV_FONT_FMT_TXT_LARGE == 0 limits
    box_w = min(255, box_w)
    box_h = min(255, box_h)
    ofs_x = max(-128, min(127, left))
    ofs_y = max(-128, min(127, -bottom))

    pad = 4
    img = Image.new("L", (box_w + pad * 2, box_h + pad * 2), 0)
    draw = ImageDraw.Draw(img)
    draw.text((pad - left, pad - top), ch, fill=255, font=font, anchor="ls")
    cropped = img.crop((pad, pad, pad + box_w, pad + box_h))
    raw = list(cropped.getdata())

    # Pack 4bpp MSB-first nibble stream
    packed = bytearray()
    n = len(raw)
    for i in range(0, n, 2):
        hi = (raw[i] * 15 + 127) // 255
        if i + 1 < n:
            lo = (raw[i + 1] * 15 + 127) // 255
        else:
            lo = 0
        packed.append(((hi & 0x0F) << 4) | (lo & 0x0F))

    return (box_w, box_h, ofs_x, ofs_y, adv_fp4, bytes(packed))


def build_cmaps(valid_cps: list[int]):
    """Split sorted valid_cps into LVGL cmap descriptors (each range span <= 65535)."""
    ascii_cps = [cp for cp in valid_cps if 0x20 <= cp <= 0x7E]
    other_cps = [cp for cp in valid_cps if cp > 0x7E]

    cmaps = []
    # 1. ASCII contiguous FORMAT0_TINY if full 0x20..0x7E
    if len(ascii_cps) == 95 and ascii_cps[0] == 0x20 and ascii_cps[-1] == 0x7E:
        cmaps.append({
            "type": "LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY",
            "range_start": 32,
            "range_length": 95,
            "glyph_id_start": 1,
            "cps": ascii_cps,
            "unicode_list": None,
        })
        next_gid = 1 + len(ascii_cps)
    else:
        other_cps = ascii_cps + other_cps
        next_gid = 1

    # 2. Group remaining codepoints into spans <= 60000
    if other_cps:
        groups = []
        cur = [other_cps[0]]
        for cp in other_cps[1:]:
            if cp - cur[0] > 60000:
                groups.append(cur)
                cur = [cp]
            else:
                cur.append(cp)
        groups.append(cur)

        for grp in groups:
            r_start = grp[0]
            r_len = grp[-1] - r_start + 1
            u_list = [cp - r_start for cp in grp]
            cmaps.append({
                "type": "LV_FONT_FMT_TXT_CMAP_SPARSE_TINY",
                "range_start": r_start,
                "range_length": r_len,
                "glyph_id_start": next_gid,
                "cps": grp,
                "unicode_list": u_list,
            })
            next_gid += len(grp)

    return cmaps


def generate_font_c(font_name: str, fallback_name: str, px_size: int, bold: bool, cps: list[int]) -> tuple[Path, int, int]:
    font_path = pick_font_path(bold)
    font = ImageFont.truetype(font_path, px_size)
    ascent, descent = font.getmetrics()
    line_height = ascent + descent
    base_line = descent
    missing_sig = glyph_missing_signature(font)

    glyphs = []
    valid_cps = []
    skipped = []
    for cp in cps:
        ch = chr(cp)
        res = render_glyph_4bpp(font, ch, missing_sig)
        if res is None:
            skipped.append((cp, ch))
            continue
        valid_cps.append(cp)
        glyphs.append((cp, ch, res))

    if skipped:
        print(f"[{font_name}] ERROR: Skipped {len(skipped)} unsupported chars: " +
              ", ".join(f"U+{cp:04X}({ch})" for cp, ch in skipped[:20]))
        raise RuntimeError(f"{font_name} has {len(skipped)} missing glyphs!")

    cmaps = build_cmaps(valid_cps)

    bitmap_bytes = bytearray()
    glyph_dsc_lines = [
        "    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0}, /* id 0 reserved */"
    ]
    bitmap_lines = []

    for cp, ch, (bw, bh, ox, oy, adv_fp4, packed) in glyphs:
        bidx = len(bitmap_bytes)
        bitmap_bytes.extend(packed)
        safe_ch = ch if (0x20 <= cp < 0x7F and ch not in ("\\", '"', "*")) else f"U+{cp:04X}"
        glyph_dsc_lines.append(
            f"    {{.bitmap_index = {bidx}, .adv_w = {adv_fp4}, .box_w = {bw}, "
            f".box_h = {bh}, .ofs_x = {ox}, .ofs_y = {oy}}}, /* U+{cp:04X} {safe_ch} */"
        )
        if packed:
            hex_str = ", ".join(f"0x{b:02x}" for b in packed)
            bitmap_lines.append(f"    /* U+{cp:04X} */\n    {hex_str},")

    # Ensure non-empty bitmap array
    if not bitmap_bytes:
        bitmap_lines.append("    0x00")

    cmap_c_blocks = []
    ulist_blocks = []
    for idx, cm in enumerate(cmaps):
        if cm["unicode_list"] is not None:
            uname = f"unicode_list_{idx}"
            vals = ", ".join(f"0x{v:x}" for v in cm["unicode_list"])
            ulist_blocks.append(f"static const uint16_t {uname}[] = {{\n    {vals}\n}};")
            u_ptr = uname
            l_len = len(cm["unicode_list"])
        else:
            u_ptr = "NULL"
            l_len = 0

        cmap_c_blocks.append(
            f"    {{\n"
            f"        .range_start = {cm['range_start']}, .range_length = {cm['range_length']}, "
            f".glyph_id_start = {cm['glyph_id_start']},\n"
            f"        .unicode_list = {u_ptr}, .glyph_id_ofs_list = NULL, .list_length = {l_len}, "
            f".type = {cm['type']}\n"
            f"    }}"
        )

    out_path = FONTS_OUT_DIR / f"{font_name}.c"
    c_src = f"""/*******************************************************************************
 * Auto-generated by gen_lvgl_fonts.py
 * Font: {os.path.basename(font_path)} | Size: {px_size}px | Bpp: 4 | Glyphs: {len(valid_cps)}
 * Bitmap bytes: {len(bitmap_bytes)}
 ******************************************************************************/

#include "lvgl.h"
#include "cpet_fonts.h"

static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {{
{chr(10).join(bitmap_lines)}
}};

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {{
{chr(10).join(glyph_dsc_lines)}
}};

{chr(10).join(ulist_blocks)}

static const lv_font_fmt_txt_cmap_t cmaps[] = {{
{",".join(cmap_c_blocks)}
}};

static lv_font_fmt_txt_glyph_cache_t cache;

static const lv_font_fmt_txt_dsc_t font_dsc = {{
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = {len(cmaps)},
    .bpp = 4,
    .kern_classes = 0,
    .bitmap_format = 0,
    .cache = &cache
}};

const lv_font_t {font_name} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {line_height},
    .base_line = {base_line},
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = -1,
    .underline_thickness = 1,
    .dsc = &font_dsc,
    .fallback = &{fallback_name}
}};
"""
    FONTS_OUT_DIR.mkdir(parents=True, exist_ok=True)
    out_path.write_text(c_src, encoding="utf-8")
    return out_path, len(valid_cps), len(bitmap_bytes)


def main():
    scanned_all, scanned_cjk = scan_project_codepoints()
    common_unique = {ord(ch) for ch in COMMON_CN_CHARS if is_cjk_char(ord(ch))}
    core_unique = {ord(ch) for ch in CORE_CN_CHARS if is_cjk_char(ord(ch))}
    print(
        f"Scanned project CJK chars: {len(scanned_cjk)} | "
        f"COMMON_CN_CHARS unique: {len(common_unique)} | "
        f"CORE_CN_CHARS unique: {len(core_unique)}"
    )

    cps_full = build_font_codepoints(scanned_all, COMMON_CN_CHARS)
    cps_core = build_font_codepoints(scanned_all, CORE_CN_CHARS)

    specs = [
        ("cpet_font_cn_16", "lv_font_montserrat_16", 16, False, cps_full),
        ("cpet_font_cn_20", "lv_font_montserrat_20", 20, False, cps_full),
        ("cpet_font_cn_26", "lv_font_montserrat_26", 26, True, cps_core),
    ]
    total_bytes = 0
    for name, fb, sz, bold, cps in specs:
        assert scanned_cjk.issubset(cps), f"{name} missing scanned CJK codepoints!"
        p, cnt, bsz = generate_font_c(name, fb, sz, bold, cps)
        total_bytes += bsz
        print(
            f"Generated {p.name}: {cnt} glyphs "
            f"(scanned CJK missing=0), bitmap={bsz} bytes ({bsz/1024:.1f} KB)"
        )

    print(
        f"Total font bitmap payload: {total_bytes} bytes "
        f"({total_bytes/1024:.1f} KB, {total_bytes/(1024*1024):.3f} MB)"
    )


if __name__ == "__main__":
    main()
