// ========================================================================
// 由 gen_client_consts.py 从 command_metadata.json 生成，勿手改。
// GENERATED FILE -- do not edit by hand. Regenerate with:
//   python plans/architecture-improvement/m5/gen_client_consts.py
// Check for drift with:
//   python plans/architecture-improvement/m5/gen_client_consts.py --check
//
// scope: ETW / HIDEPAGE / APC ioctl families + registry channel
//
// inputs (sha256 of the exact bytes this file was generated from):
//   plans/architecture-improvement/m5/command_metadata.json        985f41f71917b7a24bdef1aaf7b94b4a34d7962235c0e7abe5d43219c69f4eb6
//   YuanGuardHV/hv/common/control_ioctl.h                          05b984e01278631b8ee15ae5dca64ae48a053234886b83b1fba890f36487d3af
//   YuanGuardHV/hv/common/yghv_regchan.h                           ce9b71c613269dd6f2319152620dcf0f5dc7dce8602706e2d82d3e3bfce7b987
//   YuanGuardHV/hv/features/yghv_etw_adapter.c                     f16d4751420447784e8c147a1ecdbf183de2e4f0b71922d5350efa9b8a058e4a
//   YuanGuardHV/hv/features/yghv_hide_adapter.c                    1290cd68dd3496704c27f65c8ae2096aa3e39f954c3786dfa4c379d2a0b5550a
//   YuanGuardHV/hv/features/yghv_apc_adapter.c                     fd2105027efda3c141026b50bb5054cdaaca52af365fb6938e76d585b34a0c1a
// ========================================================================

/**
 * Client-side wire constants for the ETW / HIDEPAGE / APC pilot and the
 * registry channel. Generated; the header above names the inputs and hashes.
 */
public final class YghvClientConsts {

    private YghvClientConsts() {
    }

    /* YGHV_CTL_CODE(device, fn, method, access) = (device << 16) | (access << 14) | (fn << 2) | method */
    public static final int YGHV_IOCTL_DEVICE_TYPE = 0x5947;
    public static final int YGHV_IOCTL_METHOD = 0;
    public static final int YGHV_IOCTL_ACCESS = 0;

    /* IOCTL_YGHV_ETW -- function 0x83C, auth=AUTH_IOCTL, context=PASSIVE_IOCTL */
    public static final int YGHV_ETW_FN = 0x83C;
    public static final int YGHV_ETW_CTL_CODE = 0x594720F0;
    public static final int YGHV_ETW_REQ_BYTES = 24;
    public static final int YGHV_ETW_REQ_OFFSET_OP = 0;
    public static final int YGHV_ETW_REQ_OFFSET_PAD = 4;
    public static final int YGHV_ETW_REQ_OFFSET_A = 8;
    public static final int YGHV_ETW_REQ_OFFSET_B = 16;
    /* the reply buffer the driver requires */
    public static final int YGHV_ETW_REPLY_BUFFER_QWORDS = 8;
    public static final int YGHV_ETW_REPLY_BUFFER_BYTES = 64;
    public static final int YGHV_ETW_OP_QUERY = 0;
    public static final int YGHV_ETW_OP_CLEAR = 1;
    public static final int YGHV_ETW_OP_RESTORE = 2;
    public static final int YGHV_ETW_OP_STATS = 3;
    /* ETW op 0 (QUERY): reply is 24 bytes */
    public static final int YGHV_ETW_QUERY_REPLY_BYTES = 24;
    public static final int YGHV_ETW_QUERY_REPLY_OFFSET_FLAGS = 0;
    public static final int YGHV_ETW_QUERY_REPLY_OFFSET_REASON = 8;
    public static final int YGHV_ETW_QUERY_REPLY_OFFSET_LAST_STATUS = 16;
    /* ETW op 1 (CLEAR): reply is 64 bytes */
    public static final int YGHV_ETW_CLEAR_REPLY_BYTES = 64;
    public static final int YGHV_ETW_CLEAR_REPLY_OFFSET_FLAGS_BEFORE = 0;
    public static final int YGHV_ETW_CLEAR_REPLY_OFFSET_FLAGS_AFTER = 8;
    public static final int YGHV_ETW_CLEAR_REPLY_OFFSET_CHANGED = 16;
    public static final int YGHV_ETW_CLEAR_REPLY_OFFSET_REASON = 24;
    public static final int YGHV_ETW_CLEAR_REPLY_OFFSET_QUERIES = 32;
    public static final int YGHV_ETW_CLEAR_REPLY_OFFSET_UPDATES = 40;
    public static final int YGHV_ETW_CLEAR_REPLY_OFFSET_RESTORES = 48;
    public static final int YGHV_ETW_CLEAR_REPLY_OFFSET_ENTRY_VA = 56;
    /* ETW op 2 (RESTORE): reply is 64 bytes */
    public static final int YGHV_ETW_RESTORE_REPLY_BYTES = 64;
    public static final int YGHV_ETW_RESTORE_REPLY_OFFSET_FLAGS_BEFORE = 0;
    public static final int YGHV_ETW_RESTORE_REPLY_OFFSET_FLAGS_AFTER = 8;
    public static final int YGHV_ETW_RESTORE_REPLY_OFFSET_CHANGED = 16;
    public static final int YGHV_ETW_RESTORE_REPLY_OFFSET_REASON = 24;
    public static final int YGHV_ETW_RESTORE_REPLY_OFFSET_QUERIES = 32;
    public static final int YGHV_ETW_RESTORE_REPLY_OFFSET_UPDATES = 40;
    public static final int YGHV_ETW_RESTORE_REPLY_OFFSET_RESTORES = 48;
    public static final int YGHV_ETW_RESTORE_REPLY_OFFSET_ENTRY_VA = 56;
    /* ETW op 3 (STATS): reply is 32 bytes */
    public static final int YGHV_ETW_STATS_REPLY_BYTES = 32;
    public static final int YGHV_ETW_STATS_REPLY_OFFSET_UPDATES = 0;
    public static final int YGHV_ETW_STATS_REPLY_OFFSET_QUERIES = 8;
    public static final int YGHV_ETW_STATS_REPLY_OFFSET_RESTORES = 16;
    public static final int YGHV_ETW_STATS_REPLY_OFFSET_LAST_REASON = 24;

    /* IOCTL_YGHV_HIDEPAGE -- function 0x83D, auth=AUTH_IOCTL, context=PASSIVE_IOCTL */
    public static final int YGHV_HIDEPAGE_FN = 0x83D;
    public static final int YGHV_HIDEPAGE_CTL_CODE = 0x594720F4;
    public static final int YGHV_HIDEPAGE_REQ_BYTES = 40;
    public static final int YGHV_HIDEPAGE_REQ_OFFSET_OP = 0;
    public static final int YGHV_HIDEPAGE_REQ_OFFSET_PAD = 4;
    public static final int YGHV_HIDEPAGE_REQ_OFFSET_GPA = 8;
    public static final int YGHV_HIDEPAGE_REQ_OFFSET_VA = 16;
    public static final int YGHV_HIDEPAGE_REQ_OFFSET_DECOY = 24;
    public static final int YGHV_HIDEPAGE_REQ_OFFSET_PID = 32;
    /* the reply buffer the driver requires */
    public static final int YGHV_HIDEPAGE_REPLY_BUFFER_QWORDS = 8;
    public static final int YGHV_HIDEPAGE_REPLY_BUFFER_BYTES = 64;
    public static final int YGHV_HIDEPAGE_OP_HIDE = 0;
    public static final int YGHV_HIDEPAGE_OP_UNHIDE = 1;
    public static final int YGHV_HIDEPAGE_OP_STATS = 2;
    public static final int YGHV_HIDEPAGE_OP_COUNT = 3;
    /* HIDEPAGE op 0 (HIDE): reply is 48 bytes */
    public static final int YGHV_HIDEPAGE_HIDE_REPLY_BYTES = 48;
    public static final int YGHV_HIDEPAGE_HIDE_REPLY_OFFSET_OK = 0;
    public static final int YGHV_HIDEPAGE_HIDE_REPLY_OFFSET_WHY = 8;
    public static final int YGHV_HIDEPAGE_HIDE_REPLY_OFFSET_COUNT = 16;
    public static final int YGHV_HIDEPAGE_HIDE_REPLY_OFFSET_ZERO_PAGE = 24;
    public static final int YGHV_HIDEPAGE_HIDE_REPLY_OFFSET_LAST_RISK = 32;
    public static final int YGHV_HIDEPAGE_HIDE_REPLY_OFFSET_XPAGE_LAST_STAGE = 40;
    /* HIDEPAGE op 1 (UNHIDE): reply is 24 bytes */
    public static final int YGHV_HIDEPAGE_UNHIDE_REPLY_BYTES = 24;
    public static final int YGHV_HIDEPAGE_UNHIDE_REPLY_OFFSET_OK = 0;
    public static final int YGHV_HIDEPAGE_UNHIDE_REPLY_OFFSET_WHY = 8;
    public static final int YGHV_HIDEPAGE_UNHIDE_REPLY_OFFSET_COUNT = 16;
    /* HIDEPAGE op 2 (STATS): reply is 32 bytes */
    public static final int YGHV_HIDEPAGE_STATS_REPLY_BYTES = 32;
    public static final int YGHV_HIDEPAGE_STATS_REPLY_OFFSET_INSTALLS = 0;
    public static final int YGHV_HIDEPAGE_STATS_REPLY_OFFSET_RESTORES = 8;
    public static final int YGHV_HIDEPAGE_STATS_REPLY_OFFSET_FAILURES = 16;
    public static final int YGHV_HIDEPAGE_STATS_REPLY_OFFSET_LIVE = 24;
    /* HIDEPAGE op 3 (COUNT): reply is 8 bytes */
    public static final int YGHV_HIDEPAGE_COUNT_REPLY_BYTES = 8;
    public static final int YGHV_HIDEPAGE_COUNT_REPLY_OFFSET_COUNT = 0;

    /* IOCTL_YGHV_APC -- function 0x83E, auth=AUTH_IOCTL, context=PASSIVE_IOCTL */
    public static final int YGHV_APC_FN = 0x83E;
    public static final int YGHV_APC_CTL_CODE = 0x594720F8;
    public static final int YGHV_APC_REQ_BYTES = 24;
    public static final int YGHV_APC_REQ_OFFSET_OP = 0;
    public static final int YGHV_APC_REQ_OFFSET_PAD = 4;
    public static final int YGHV_APC_REQ_OFFSET_A = 8;
    public static final int YGHV_APC_REQ_OFFSET_B = 16;
    /* the reply buffer the driver requires */
    public static final int YGHV_APC_REPLY_BUFFER_QWORDS = 8;
    public static final int YGHV_APC_REPLY_BUFFER_BYTES = 64;
    public static final int YGHV_APC_OP_RUN = 0;
    public static final int YGHV_APC_OP_STATS = 1;
    /* APC op 0 (RUN): reply is 64 bytes */
    public static final int YGHV_APC_RUN_REPLY_BYTES = 64;
    public static final int YGHV_APC_RUN_REPLY_OFFSET_REASON = 0;
    public static final int YGHV_APC_RUN_REPLY_OFFSET_TID_CHOSEN = 8;
    public static final int YGHV_APC_RUN_REPLY_OFFSET_RIP_AFTER = 16;
    public static final int YGHV_APC_RUN_REPLY_OFFSET_THREADS_SEEN = 24;
    public static final int YGHV_APC_RUN_REPLY_OFFSET_GUI_THREADS = 32;
    public static final int YGHV_APC_RUN_REPLY_OFFSET_FROZEN_SKIPPED = 40;
    /* APC op 1 (STATS): reply is 32 bytes */
    public static final int YGHV_APC_STATS_REPLY_BYTES = 32;
    public static final int YGHV_APC_STATS_REPLY_OFFSET_ATTEMPTS = 0;
    public static final int YGHV_APC_STATS_REPLY_OFFSET_OK = 8;
    public static final int YGHV_APC_STATS_REPLY_OFFSET_NO_GUI = 16;
    public static final int YGHV_APC_STATS_REPLY_OFFSET_FRAME_FAIL = 24;

    /* registry channel: write cmd, the driver writes rsp */
    public static final int YGHV_REG_MAGIC = 0x59474331;
    public static final int YGHV_REG_REQUEST_BYTES = 40;
    public static final int YGHV_REG_REPLY_BYTES = 56;
    public static final int YGHV_REG_REQ_OFFSET_MAGIC = 0;
    public static final int YGHV_REG_REQ_OFFSET_OP = 4;
    public static final int YGHV_REG_REQ_OFFSET_ARG0 = 8;
    public static final int YGHV_REG_REQ_OFFSET_ARG1 = 16;
    public static final int YGHV_REG_REQ_OFFSET_ARG2 = 24;
    public static final int YGHV_REG_REQ_OFFSET_ARG3 = 32;
    public static final int YGHV_REG_RSP_OFFSET_MAGIC = 0;
    public static final int YGHV_REG_RSP_OFFSET_REASON = 4;
    public static final int YGHV_REG_RSP_OFFSET_OUT = 8;
    public static final int YGHV_RC_PING = 0;
    public static final int YGHV_RC_ETW_QUERY = 1;
    public static final int YGHV_RC_ETW_APPLY = 2;
    public static final int YGHV_RC_HIDE_PAGE = 3;
    public static final int YGHV_RC_UNHIDE = 4;
    public static final int YGHV_RC_APC_RUN = 5;
}
