/*
 * Toshiba TC358743XBG registers used by this driver. Addresses and bit meanings follow the
 * chip's register map (REF_01) and register-setting guide (REF_02); 0x0000-0x0FFF are 16- or
 * 32-bit registers, 0x8000 and up 8-bit HDMI registers. Data is little-endian, addresses
 * big-endian on the I2C bus.
 */
#pragma once

/* system */
#define TC_CHIPID           0x0000      /* [15:8] chip ID (0x00), [7:0] revision */
#define TC_SYSCTL           0x0002
#define   TC_SYSCTL_IRRST     0x0800
#define   TC_SYSCTL_CECRST    0x0400
#define   TC_SYSCTL_CTXRST    0x0200
#define   TC_SYSCTL_HDMIRST   0x0100
#define   TC_SYSCTL_SLEEP     0x0001
#define TC_CONFCTL          0x0004
#define   TC_CONFCTL_YCBCRFMT_MASK   0x00C0
#define   TC_CONFCTL_YCBCRFMT_422_8  0x00C0
#define   TC_CONFCTL_AUTOINDEX       0x0004
#define   TC_CONFCTL_ABUFEN          0x0002
#define   TC_CONFCTL_VBUFEN          0x0001
#define TC_FIFOCTL          0x0006
#define TC_PLLCTL0          0x0020      /* [15:12] PRD-1, [8:0] FBD-1 */
#define TC_PLLCTL1          0x0022
#define   TC_PLLCTL1_FRS_SHIFT 10
#define   TC_PLLCTL1_FRS_MASK  0x0C00
#define   TC_PLLCTL1_CKEN      0x0010
#define   TC_PLLCTL1_RESETB    0x0002
#define   TC_PLLCTL1_PLL_EN    0x0001

/* CSI-2 transmitter (32-bit) */
#define TC_CLW_CNTRL        0x0140
#define TC_D0W_CNTRL        0x0144
#define TC_D1W_CNTRL        0x0148
#define TC_D2W_CNTRL        0x014C
#define TC_D3W_CNTRL        0x0150
#define   TC_LANEDISABLE      0x00000001
#define TC_STARTCNTRL       0x0204
#define TC_LINEINITCNT      0x0210
#define TC_LPTXTIMECNT      0x0214
#define TC_TCLK_HEADERCNT   0x0218
#define TC_TCLK_TRAILCNT    0x021C
#define TC_THS_HEADERCNT    0x0220
#define TC_TWAKEUP          0x0224
#define TC_TCLK_POSTCNT     0x0228
#define TC_THS_TRAILCNT     0x022C
#define TC_HSTXVREGCNT      0x0230
#define TC_HSTXVREGEN       0x0234      /* bit 0 clock lane, bits 1-4 data lanes 0-3 */
#define TC_TXOPTIONCNTRL    0x0238
#define   TC_CONTCLKMODE      0x00000001
#define TC_CSI_CONFW        0x0500
#define   TC_CONFW_SET          0xA0000000
#define   TC_CONFW_CLEAR        0xC0000000
#define   TC_CONFW_CSI_CONTROL  0x03000000
#define   TC_CONFW_INT_ENA      0x06000000
#define   TC_CONFW_ERR_INTENA   0x14000000
#define   TC_CONFW_ERR_HALT     0x15000000
#define   TC_CSI_MODE           0x00008000
#define   TC_TXHSMD             0x00000080
#define   TC_NOL_SHIFT          1           /* number of lanes - 1 */
#define   TC_TXBRK              0x00000002
#define   TC_QUNK               0x00000010
#define   TC_WCER               0x00000100
#define   TC_INER               0x00000200
#define   TC_INTER              0x00000004
#define TC_CSI_START        0x0518

/* HDMI receiver (8-bit) */
#define TC_SYS_INT          0x8502
#define TC_SYS_STATUS       0x8520
#define   TC_S_SYNC           0x80
#define   TC_S_HDMI           0x10
#define   TC_S_PHY_PLL        0x04
#define   TC_S_TMDS           0x02
#define   TC_S_DDC5V          0x01
#define TC_VI_STATUS1       0x8522
#define   TC_S_V_INTERLACE    0x01
#define TC_PHY_CTL0         0x8531
#define   TC_PHY_SYSCLK_IND   0x02
#define TC_PHY_CTL1         0x8532
#define TC_PHY_CTL2         0x8533
#define TC_PHY_EN           0x8534
#define   TC_ENABLE_PHY       0x01
#define TC_PHY_BIAS         0x8536
#define TC_PHY_CSQ          0x853F
#define TC_SYS_FREQ0        0x8540
#define TC_SYS_FREQ1        0x8541
#define TC_DDC_CTL          0x8543
#define   TC_DDC5V_MODE_MASK  0x03
#define   TC_DDC5V_100MS      0x02
#define TC_HPD_CTL          0x8544
#define   TC_HPD_OUT0         0x01
#define TC_ANA_CTL          0x8545
#define   TC_APPL_PCSX_NORMAL 0x30
#define   TC_ANALOG_ON        0x01
#define TC_AVM_CTL          0x8546
#define TC_HDMI_DET         0x8552
#define TC_HDCP_MODE        0x8560
#define   TC_MANUAL_AUTH      0x02
#define TC_VI_MODE          0x8570
#define   TC_RGB_DVI          0x08
#define TC_VOUT_SET2        0x8573
#define   TC_SEL422           0x80
#define   TC_VOUT_422FIL_100  0x40
#define   TC_VOUTCOLORMODE_MASK 0x03
#define   TC_VOUTCOLORMODE_AUTO 0x01
#define TC_VOUT_SET3        0x8574
#define   TC_VOUT_EXTCNT      0x08
#define TC_VI_REP           0x8576
#define   TC_VOUT_COLOR_SEL_MASK 0xE0
#define   TC_VOUT_COLOR_601_YCBCR_LIMITED 0x60
#define   TC_VOUT_COLOR_RGB_FULL 0x00
#define TC_VI_MUTE          0x857F
#define   TC_AUTO_MUTE        0xC0
#define   TC_VI_MUTE_BIT      0x10
#define TC_DE_WIDTH_H_LO    0x8582
#define TC_DE_WIDTH_H_HI    0x8583
#define TC_DE_WIDTH_V_LO    0x8588
#define TC_DE_WIDTH_V_HI    0x8589
#define TC_H_SIZE_LO        0x858A
#define TC_H_SIZE_HI        0x858B
#define TC_V_SIZE_LO        0x858C
#define TC_V_SIZE_HI        0x858D
#define TC_FV_CNT_LO        0x85A1
#define TC_FV_CNT_HI        0x85A2
#define TC_FH_MIN0          0x85AA
#define TC_FH_MIN1          0x85AB
#define TC_FH_MAX0          0x85AC
#define TC_FH_MAX1          0x85AD
#define TC_HV_RST           0x85AF
#define TC_EDID_MODE        0x85C7
#define   TC_EDID_MODE_MASK   0x03
#define   TC_EDID_MODE_E_DDC  0x02
#define TC_EDID_LEN1        0x85CA
#define TC_EDID_LEN2        0x85CB
#define TC_LOCKDET_REF0     0x8630
#define TC_LOCKDET_REF1     0x8631
#define TC_LOCKDET_REF2     0x8632
#define TC_NCO_F0_MOD       0x8670
#define   TC_NCO_F0_MOD_MASK  0x03
#define   TC_NCO_F0_MOD_27MHZ 0x01
#define TC_PK_INT_MODE      0x8709
#define TC_NO_PKT_LIMIT     0x870B
#define TC_NO_PKT_CLR       0x870C
#define TC_ERR_PK_LIMIT     0x870D
#define TC_NO_PKT_LIMIT2    0x870E
#define TC_EDID_RAM         0x8C00
#define TC_NO_GDB_LIMIT     0x9007
#define TC_CECHCLK          0x0028
#define TC_CECLCLK          0x002A
