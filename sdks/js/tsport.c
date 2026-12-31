/* tsport.c: the enums of TypeScript, see jsport.h.
 *
 * "export enum Op { Eq, .. }" of index.d.ts is a promise that an object is there when the program runs, with the names and, the other way round, the numbers: Op.Eq is 0 and
 * Op[0] is "Eq". The numbers are taken from the headers here and stand nowhere else, so index.d.ts names the members without them. A new member needs a line in both. */
#include "jsport.h"

typedef struct { const char *name; int value; } VtsMember;
typedef struct { const char *name; const VtsMember *m; } VtsEnum;

static const VtsMember vts_op[] = {{"Eq", W5_OP_EQ}, {"Ne", W5_OP_NE}, {"Lt", W5_OP_LT}, {"Le", W5_OP_LE}, {"Gt", W5_OP_GT}, {"Ge", W5_OP_GE}, {"Between", W5_OP_BETWEEN},
    {"IsNull", W5_OP_IS_NULL}, {"IsNotNull", W5_OP_IS_NOT_NULL}, {"Prefix", W5_OP_PREFIX}, {NULL, 0}};
static const VtsMember vts_mode[] = {{"New", W5SW_NEW}, {"Append", W5SW_APPEND}, {"Upsert", W5SW_UPSERT}, {"Update", W5SW_UPDATE}, {"Delete", W5SW_DELETE}, {NULL, 0}};
static const VtsMember vts_change[] = {{"Append", W5OP_APPEND}, {"Update", W5OP_UPDATE}, {"Delete", W5OP_DELETE}, {"Upsert", W5OP_UPSERT}, {NULL, 0}};
static const VtsMember vts_cell[] = {{"Null", VDB_T_NULL}, {"Bool", VDB_T_BOOL}, {"Int", VDB_T_INT}, {"Float", VDB_T_FLOAT}, {"Decimal", VDB_T_DECIMAL}, {"Date", VDB_T_DATE},
    {"Text", VDB_T_TEXT}, {"Bytes", VDB_T_BYTES}, {"Json", VDB_T_JSON}, {NULL, 0}};
static const VtsMember vts_sync[] = {{"Each", VDB_R_EACH}, {"Always", VDB_R_ALWAYS}, {"EverySec", VDB_R_EVERYSEC}, {"No", VDB_R_NO}, {NULL, 0}};
static const VtsMember vts_open[] = {{"Create", VGO_CREATE}, {"ReadOnly", VGO_READ_ONLY}, {"NoCompanion", VGO_NO_COMPANION}, {"Normal", VGO_NORMAL}, {"PurgeNow", VGO_PURGE_NOW}, {NULL, 0}};
static const VtsMember vts_do[] = {{"Use", VDB_DO_USE}, {"Begin", VDB_DO_BEGIN}, {"BeginNow", VDB_DO_BEGIN_NOW}, {"Commit", VDB_DO_COMMIT}, {"Rollback", VDB_DO_ROLLBACK},
    {"Savepoint", VDB_DO_SAVEPOINT}, {"Release", VDB_DO_RELEASE}, {"WalOn", VDB_DO_WAL_ON}, {"WalOff", VDB_DO_WAL_OFF}, {"Checkpoint", VDB_DO_CHECKPOINT}, {"Vacuum", VDB_DO_VACUUM},
    {"Verify", VDB_DO_VERIFY}, {"State", VDB_DO_STATE}, {"Databases", VDB_DO_DATABASES}, {"Tables", VDB_DO_TABLES}, {"CreateDatabase", VDB_DO_CREATE_DB},
    {"RenameDatabase", VDB_DO_RENAME_DB}, {"DropDatabase", VDB_DO_DROP_DB}, {"Rename", VDB_DO_RENAME}, {"Drop", VDB_DO_DROP}, {"Fold", VDB_DO_FOLD}, {"Rules", VDB_DO_BLOCK},
    {"ToPlain", VDB_DO_TO_PLAIN}, {"Programs", VDB_DO_CODE_LIST}, {"ApprovePrograms", VDB_DO_CODE_APPROVE}, {"SaveProgram", VDB_DO_CODE_PUT},
    {"DropProgram", VDB_DO_CODE_DROP}, {"CheckProgram", VDB_DO_CODE_CHECK}, {"Login", VDB_DO_LOGIN},
    {"LookAtProgram", VDB_DO_CODE_LOOK}, {"SetProgram", VDB_DO_CODE_SET}, {"ProgramChanges", VDB_DO_CODE_CHANGES}, {"ProgramUses", VDB_DO_CODE_USES}, {"AlterProgram", VDB_DO_CODE_ALTER},
    {"ImportPrograms", VDB_DO_CODE_IMPORT}, {"Trial", VDB_DO_TRIAL}, {"Step", VDB_DO_CODE_STEP}, {"ChangeRights", VDB_DO_CODE_RIGHTS}, {"Sheet", VDB_DO_CODE_SHEET}, {"Text", VDB_DO_CODE_TEXT}, {"Faults", VDB_DO_FAULTS}, {NULL, 0}};
static const VtsMember vts_log[] = {{"Start", VCOL_LOG_START}, {"Stop", VCOL_LOG_STOP}, {"Flush", VCOL_LOG_FLUSH}, {"Levels", VCOL_LOG_LEVELS}, {"Limits", VCOL_LOG_LIMITS},
    {"Output", VCOL_LOG_OUTPUT}, {"Remove", VCOL_LOG_REMOVE}, {"Metrics", VCOL_LOG_METRICS}, {"End", VCOL_LOG_END}, {"AuditStart", VCOL_LOG_AUDIT_START},
    {"AuditStop", VCOL_LOG_AUDIT_STOP}, {"AuditEvent", VCOL_LOG_AUDIT_EVENT}, {"AuditSign", VCOL_LOG_AUDIT_SIGN}, {"AuditVerify", VCOL_LOG_AUDIT_VERIFY}, {NULL, 0}};
static const VtsMember vts_work[] = {{"Start", VCOL_WORK_START}, {"Wait", VCOL_WORK_WAIT}, {"Next", VCOL_WORK_NEXT}, {"Cancel", VCOL_WORK_CANCEL}, {"Forget", VCOL_WORK_FORGET},
    {"State", VCOL_WORK_STATE}, {"Limits", VCOL_WORK_LIMITS}, {"Drain", VCOL_WORK_DRAIN}, {"End", VCOL_WORK_END}, {NULL, 0}};
static const VtsMember vts_error[] = {{"Argument", VU_E_ARG}, {"NotFound", VU_E_NOTFOUND}, {"Exists", VU_E_EXISTS}, {"Permission", VU_E_PERM}, {"IO", VU_E_IO}, {"Busy", VU_E_BUSY},
    {"Full", VU_E_FULL}, {"Corrupt", VU_E_CORRUPT}, {"Schema", VU_E_SCHEMA}, {"Data", VU_E_DATA}, {"Limit", VU_E_LIMIT}, {"Conflict", VU_E_CONFLICT}, {"Fenced", VU_E_FENCED},
    {"Unsupported", VU_E_UNSUPPORTED}, {"Other", VU_E_OTHER}, {NULL, 0}};
static const VtsMember vts_cap[] = {{"Zstd", (int)W5_CAP_ZSTD}, {"Lzma", (int)W5_CAP_LZMA}, {"Gsrvq", (int)W5_CAP_GSRVQ}, {"TimeTree", (int)W5_CAP_DTR5}, {"Url", (int)W5_CAP_URL5},
    {"Fec", (int)W5_CAP_FEC5}, {"Ed25519", (int)W5_CAP_ED25519}, {"AppendColumns", (int)W5_CAP_APPEND_COLS}, {"Arrow", (int)W5_CAP_ARROW_C}, {"VirtualIO", (int)W5_CAP_VIRTUAL_IO},
    {"SimdX86", (int)W5_CAP_SIMD_X86}, {"Text", (int)W5_CAP_TEXT}, {"Jpeg", (int)W5_CAP_JPEG}, {NULL, 0}};

/* the second half is for index.js alone and not in index.d.ts */
static const VtsEnum vts_all[] = {{"Op", vts_op}, {"WriteMode", vts_mode}, {"KeySync", vts_sync}, {"ErrorCode", vts_error}, {"Capability", vts_cap},
    {"ChangeOp", vts_change}, {"CellType", vts_cell}, {"OpenFlag", vts_open}, {"DbCall", vts_do}, {"LogCall", vts_log}, {"WorkCall", vts_work}};

int vts_enums(napi_env env, napi_value exports) {
    for (size_t k = 0; k < sizeof vts_all / sizeof *vts_all; k++) {
        napi_value o, v, name;
        if (napi_create_object(env, &o) != napi_ok) return -1;
        for (const VtsMember *m = vts_all[k].m; m->name; m++) {
            if (napi_create_int32(env, m->value, &v) != napi_ok || napi_create_string_utf8(env, m->name, NAPI_AUTO_LENGTH, &name) != napi_ok) return -1;
            /* the number as a key: as a property, not as an element, because the codes of errors are below 0 */
            if (napi_set_property(env, o, name, v) != napi_ok || napi_set_property(env, o, v, name) != napi_ok) return -1;
        }
        if (napi_object_freeze(env, o) != napi_ok || napi_set_named_property(env, exports, vts_all[k].name, o) != napi_ok) return -1;
    }
    return 0;
}
