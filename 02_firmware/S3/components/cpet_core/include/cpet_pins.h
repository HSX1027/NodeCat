#pragma once

/* 鈹€鈹€ rev A3 澧為噺锛?026-10-24锛夆攢鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€
 * 鍙柊澧炲畾涔夈€佷笉鏀规棦鏈夊畯锛岄伩鍏嶇牬鍧忔棦鏈夋瀯寤猴細TCA P4 璇箟锛圱P_RST鈫扵P_INT锛夈€? * S3_WAKE(IO8鈫扜PIO21)銆丵MI8658A=0x6B銆丳MIC 鍩虹嚎銆佷袱鏉＄鍒欍€? * 璇﹁ cpet_pins_revA3.h锛坴0.10.54 璧?GPIO21/44/45 鐨勬棫瀹氫箟宸插垹闄わ級
 * 鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€鈹€ */
#include "cpet_pins_revA3.h"
/**
 * @file cpet_pins.h
 * @brief Cyber-Pet S3 涓昏剳寮曡剼鏄犲皠 鈥斺€?**ESP-IDF 鐗?路 v29 / TG28-ESP**
 *
 * SSoT: `寮曡剼瀵圭収琛╛v29.md` + 鏁板瓧瀛敓 `twin/`锛堢綉琛?`_dump29` 瀹炴椂鎶撳彇锛? * 涓?PlatformIO 鐗?`include/Pins.h` 鍐呭涓€鑷达紝浠呭幓鎺?Arduino 渚濊禆銆? *
 * 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲
 * 馃幆 灞忓箷 FPC 寮曡剼瀹氫箟锛?*鏉冨▉鏉ユ簮**锛歚Datasheets/AM213_spec.pdf` P.4/P.5锛? *     灞忓瀷鍙?`AM213Q410502LK`锛圤sptek 楸奸拱锛壜?2.13" LTPS AMOLED 路 410脳502
 *     椹卞姩 CO5300AF-51 + 鐢垫簮 BV6802 + 瑙︽懜 CST820 路 鎺ュ彛 QSPI
 * 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲
 *   FPC 1  AMOLED_RST    鈫?S3 GPIO21       FPC 13 GND
 *   FPC 2  GND                          FPC 14 GND
 *   FPC 3  AMOLED_TE     鈫?S3 GPIO5        FPC 15 VDD        鈫?瑙佷笅鏂?鈿狅笍
 *   FPC 4  AMOLED_CS     鈫?S3 GPIO9        FPC 16 TP_VDD     鈫?瑙佷笅鏂?鈿狅笍
 *   FPC 5  AMOLED_CLK    鈫?S3 GPIO10       FPC 17 TP_INT     鈫?S3 U0RXD(GPIO44)
 *   FPC 6  AMOLED_SI01   鈬?S3 GPIO12       FPC 18 TP_RST     鈫?TCA9534.P4
 *   FPC 7  AMOLED_SI00   鈬?S3 GPIO11       FPC 19 TP_SDA     鈬?TP_SDA
 *   FPC 8  GND(绀烘剰)                     FPC 20 TP_SCL     鈬?TP_SCL
 *   FPC 9  IM1 = NC                      FPC 21 GND
 *   FPC 10 IM0 = NC_MTP                  FPC 22 SPI_SI03   鈬?S3 GPIO14
 *   FPC 11 VBAT       鈫?VSYS锛堢數姹犲煙锛?*3.3~5.5V**锛? FPC 23 SPI_SI02   鈬?S3 GPIO13
 *   FPC 12 VBAT       鈫?VSYS锛堢數姹犲煙锛?                FPC 24 **VCI_EN** 鈫?瑙佷笅鏂?鉁? *
 * 馃幆 **鐢靛帇瑕佹眰锛堟潵婧愶細鍟嗗浜у搧椤?PIN鑴氬畾涔夎〃锛屾潈濞侊級**锛? *   路 `VBAT`(11/12)  = "Input Power Supply to the PMIC **3.3~5.5V**" 鈬?**`VSYS` 姝ｇ‘** 鉁? *     锛堟澶?PMIC 鎸?*灞忚浇 BV6802**锛岄潪涓绘澘 TG28锛? *   路 `VDD`(15)      = "Power supply for **LCM internal Analog**" 鈬?馃敶 **瑕佹眰 3.3V**
 *   路 `TP_VDD`(16)   = "Power supply for **CTP internal Analog**" 鈬?馃敶 **瑕佹眰 3.3V**
 *     鈬?**涓よ剼蹇呴』鎺?3.3V 鍩燂紙`VCC_3V3_SYS` / 鍙楁帶 LDO锛夛紝涓嶅彲鎺?`VSYS`锛?.2V 浼氳秴鍘嬶級**
 *   路 `VCI_EN`(24)   = "VCI Enable Input Voltage **1.8V/3.3V** (Power IC Enable pin)"
 *     鈬?**`ALDO4`(3.3V) 鍚堣** 鉁?涓旀伆濂藉疄鐜般€?*鐢?I虏C 鎺у埗灞忓紑鍏?*銆嶇殑璁捐鎰忓浘 鉁呪渽
 *   路 `AMOLED_TE`(3)    = 鎾曡杈撳嚭锛?*浣胯兘鍛戒护 `0x35` + data `0x00`**锛堝凡鍦?`amoled_co5300.c` 瀹炵幇锛? *
 * 馃敶 **瑙勬牸涔﹂噸瑕佹彁绀?*锛? *   路 灞忚鏍间功**鏄庡啓"TP IO 鐢靛帇涓?1.8V"** 鈥斺€?閭ｆ槸 `TP_SDA/SCL/INT/RST` 鐨?*閫昏緫鐢靛钩**锛? *     涓?`TP_VDD`锛堝唴閮ㄦā鎷熺數婧愶紝3.3V锛?*鏄袱鍥炰簨**锛屽嬁娣锋穯
 *   路 `VCI_EN` 鏄?*浣胯兘杈撳叆**锛圴1.1 鐗堝鍔?100K 鐢甸樆锛屽嵆榛樿涓婃媺锛夛紱灞忚浇 `BV6802`
 *     浠?`VBAT` 鑷骇 `VCI / ELVDD / ELVSS / AVDD / VGMP / VGSP` 绛? *   路 P.7 瀵归┍鍔?IC 鍙啓銆孋O5300AF-51锛?*Refer to the IC datasheet**锛夈€? *   路 鈿狅笍 鏈澘**涓嶆敮鎸佸弽鎵?*锛堣鏍间功 P.4 娉ㄦ槑"灞忓箷鎵弿鏂瑰紡锛堜笉鏀寔鍙嶆壂)"锛? *     鈬?`MADCTL` 鐨勬壂鎻忔柟鍚戝繀椤讳笌鍑哄巶涓€鑷? *   路 `TP_GND`(21) 鏄?*涓撻棬鐨勮Е鎽稿湴**锛屽嬁涓?`AMOLED` 鍦版贩涓轰竴璋堬紙鍚屽眰閾哄湴浣嗗崟鐙蛋绾挎洿浣筹級
 *
 * 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲
 * 馃敶 涓?P4 杩佺Щ棰勭暀锛氭墍鏈夊紩鑴氬畯闆嗕腑鍦?`CPET_PIN_*`锛孭4 鐗堝彧闇€鏇挎崲鏈枃浠? * 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲
 */

#include "driver/gpio.h"

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 I2C-0锛圱P_I2C, 400kHz锛夆晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺? * 涓婃媺 R14/R27 = 2.2k惟 鈫?VCC_3V3_SYS
 * 鎸傝浇锛歍G28-ESP(0x34) / TCA9534 U15(0x20) / CST820 瑙︽懜(0x15) / ES7210(0x41)
 * 鈿狅笍 鏈€荤嚎涓婃湁 4 涓笉鍚岀數婧愬煙鐨勪粠璁惧 鈬?绂佹鍗曠偣鏂建锛堣 power_mgr.c 閾佸緥锛?*/
#define CPET_I2C0_PORT        0
#define CPET_I2C0_SDA_GPIO    GPIO_NUM_1
#define CPET_I2C0_SCL_GPIO    GPIO_NUM_2
#define CPET_I2C0_HZ          400000

#define CPET_ADDR_TP_CST820   0x15
#define CPET_ADDR_TCA9534     0x20   /* U15锛坴29 鍞竴涓€棰楋紝A0/A1/A2 鎺ュ湴锛?*/
#define CPET_ADDR_PMIC_TG28   0x34
#define CPET_ADDR_ES7210      0x41

/* DPS_I2C 鍦?**PICO 渚?*锛堜笉褰?S3 绠★級锛? *   PICO GPIO21 = SDA / GPIO22 = SCL锛屼笂鎷?R59/R60 = 2.2k 鈫?VCC_3V3_PICO
 *   浠庤澶囷細QMI8658A(0x6B, ALDO1) / DPS368(0x76, ALDO2) / QMC5883P(0x2C, ALDO2) / SHT40(0x44, ALDO2) */

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 TCA9534 U15 绔彛 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 */
#define CPET_TCA_P_KEY1        0   /* 杈撳叆锛氱數婧愰敭锛堜笌 PMIC PWRON 鍏辩綉锛屾寜涓?0锛?*/
#define CPET_TCA_P_KEY2        1   /* 杈撳叆锛氭寜涓?0 */
#define CPET_TCA_P_KEY3        2   /* 杈撳叆锛氭寜涓?0 */
#define CPET_TCA_P_KEY4        3   /* 杈撳叆锛氭寜涓?0 */
#define CPET_TCA_P_TP_INT      4   /* 杈撳叆锛欳ST820 TP_INT锛堜綆鏈夋晥锛?*/
#define CPET_TCA_P_PICO_PWR_EN 5   /* 杈撳嚭锛歅ICO 鍩熶娇鑳斤紝**浣?涓婄數**锛堢粡 Q1 P-MOS锛?*/
#define CPET_TCA_P_PICO_PROG   6   /* 杈撳嚭锛歎SB 閫氶亾璺敱锛圲18.S锛夛紝浣?CH340X 渚?*/
#define CPET_TCA_P_TG_INT      7   /* 杈撳叆锛歅MIC IRQ锛堝紑婕忥紝R12 4.7k 涓婃媺锛?*/

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 QSPI 鏄剧ず锛圕O5300锛屸墹50MHz锛夆晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺? * 寮曡剼 鈫?FPC 瀵圭収鏉ヨ嚜灞忚鏍间功锛岃鏂囦欢澶?*/
#define CPET_LCD_TE_GPIO      GPIO_NUM_5    /* FPC 3  */
#define CPET_LCD_CS_GPIO      GPIO_NUM_9    /* FPC 4  */
#define CPET_LCD_CLK_GPIO     GPIO_NUM_10   /* FPC 5  */
#define CPET_LCD_SIO1_GPIO    GPIO_NUM_12   /* FPC 6  */
#define CPET_LCD_SIO0_GPIO    GPIO_NUM_11   /* FPC 7  */
#define CPET_LCD_SIO3_GPIO    GPIO_NUM_14   /* FPC 22 */
#define CPET_LCD_SIO2_GPIO    GPIO_NUM_13   /* FPC 23 */
#define CPET_LCD_QSPI_HOST    SPI2_HOST
#define CPET_LCD_MAX_HZ       50000000     /* 馃敶 鎵嬪唽纭笂闄?*/
#define CPET_LCD_DEF_HZ       50000000
#define CPET_LCD_WIDTH        410
#define CPET_LCD_HEIGHT       502

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 I2S 杈撳叆锛圗S7210锛屾寕 PMIC BLDO2锛夆晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺? * 鉁?宸茬敤 S3 鎵嬪唽 Table 7-1 鏍稿锛? *    pin37 SPICLK_P 鈫?GPIO47锛團0 鍚嶅嵈鏄?SPICLK_N_DIFF锛? *    pin36 SPICLK_N 鈫?GPIO48锛團0 鍚嶅嵈鏄?SPICLK_P_DIFF锛夆€斺€?鍚嶇О浜ゅ弶锛屽嬁鎸夊悕鐩磋繛 */
#define CPET_I2S_BCLK_GPIO    GPIO_NUM_17
#define CPET_I2S_LRCK_GPIO    GPIO_NUM_18
#define CPET_I2S_MCK_GPIO     GPIO_NUM_47
#define CPET_I2S_DIN_GPIO     GPIO_NUM_48

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 TF 鍗★紙SDMMC 4-bit锛屽悇涓?22惟锛屼笉鍙粬鐢級鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 */
#define CPET_SDMMC_CLK_GPIO   GPIO_NUM_3
#define CPET_SDMMC_CMD_GPIO   GPIO_NUM_6
#define CPET_SDMMC_D0_GPIO    GPIO_NUM_7
#define CPET_SDMMC_D1_GPIO    GPIO_NUM_8
#define CPET_SDMMC_D2_GPIO    GPIO_NUM_38
#define CPET_SDMMC_D3_GPIO    GPIO_NUM_4

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 HSPI 涓荤 鈫?PICO 缃戝叧锛?0MHz锛夆晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺? * 鉁?S3 鎵嬪唽锛歁TCK=39 / MTDO=40 / MTDI=41 / MTMS=42
 * 馃敶 **璺ㄥ煙淇″彿**锛歅ICO 鏂數鍓嶅繀椤绘妸杩?4 鏍?+ PICO_INT 缃珮闃伙紙闃插€掔亴锛?*/
#define CPET_HSPI_HOST        SPI3_HOST
#define CPET_HSPI_CS_GPIO     GPIO_NUM_42
#define CPET_HSPI_CLK_GPIO    GPIO_NUM_39
#define CPET_HSPI_MOSI_GPIO   GPIO_NUM_40
#define CPET_HSPI_MISO_GPIO   GPIO_NUM_41
#define CPET_HSPI_HZ          8000000      /* 8MHz 为实测稳态基线(200/200)，防 20MHz 触发 PICO GPIO 矩阵断言 */

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 鐢垫簮涓庣郴缁?鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲
 * rev A3锛?*GPIO45 鍙槸 flash 鐢靛帇 strap**锛圧15 10k 涓嬫媺 鈬?VDD_SPI=3.3V锛夛紝
 *      涓嶆帴浠讳綍淇″彿锛岀姝㈠綋 IO 鐢ㄣ€俆CA9534 鐨?INT# 鐜板湪鎺?**PICO IO32**锛? *      涓嶅啀鎺?S3锛堟棫鐗?GPIO45=TCA_INT 宸插垹闄わ級銆? * 馃搶 v29 **涓嶅瓨鍦?MCU_EN / 鐢垫簮鑷攣 GPIO**锛氬紑鍏虫満鐢?TG28 鐨?PWRON 纭欢璐熻矗锛? *    涓?PWROK 宸叉帴 S3_EN(CHIP_PU) 鈬?鎺夌數鑷姩澶嶄綅 SoC */
#define CPET_PICO_INT_GPIO    GPIO_NUM_46
#define CPET_S3_WAKE_GPIO     GPIO_NUM_21   /* RTC IO21 鈫?PICO IO8 (S3_WAKE锛屼綆鑴夊啿鍞ら啋 S3) */

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 UART0 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲
 * rev A3 缃戣〃锛歎0TXD(GPIO43) 涓?U0RXD(GPIO44) 鍚勮嚜鏄彧鏈変竴涓紩鑴氱殑缃戠粶
 * 锛圕H2_RXD / CH2_TXD锛夛紝**娌℃湁鐒婄洏銆佹病鏈夋祴璇曠偣**銆侴PIO44 娌℃湁琚Е鎽镐腑鏂崰鐢? * 锛堣Е鎽镐腑鏂湪 TCA9534.P4锛夛紝鎵€浠?UART0 鐨?RX 鍦ㄨ姱鐗囦笂鏄彲鐢ㄧ殑锛屽彧鏄澘涓婂紩涓嶅嚭鏉ャ€? *    路 鏃ュ織锛歎0TXD(GPIO43) 115200 8N1
 *    路 涓嬭浇锛?*S3 鍘熺敓 USB**锛圙PIO19/20锛?*/
#define CPET_UART0_TXD_GPIO   GPIO_NUM_43

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 USB OTG锛圫3 鍘熺敓锛岀粡 U18 TS3USB221A锛夛紝鍚勪覆 22惟 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 */
#define CPET_USB_DM_GPIO      GPIO_NUM_19
#define CPET_USB_DP_GPIO      GPIO_NUM_20

/* 鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲 涓嶅彲鐢ㄥ紩鑴氾紙闃茶鐢級鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲鈺愨晲
 * GPIO22~25  锛氬皝瑁呮湭寮曞嚭
 * GPIO26~32  锛歋3 鍐呴儴 Flash 鎺ュ彛锛堣繛 U134 W25Q256锛夛紝**涓嶅彲浣?GPIO**
 * GPIO33~37  锛氳鐗囧唴 8MB **Octal** PSRAM 鍗犵敤锛圫3R8锛夛紝**涓嶅彲浠栫敤**
 * GPIO36/37  锛氬嵆 SPICLK_N/P 鈫?宸蹭綔 I2S_DIN/MCK
 * XTAL_32K_P/N锛?1/22 寮曡剼鍙凤級锛氭帴 32.768kHz 鏅舵尟 X2
 * XTAL_P/N锛?3/54 寮曡剼鍙凤級锛氭帴 40MHz 涓绘櫠鎸?X1 */
