/* cfg.h - 运行配置
 *
 * 落在 exe 同目录的 config.ini，首次运行自动生成。
 * 老师电脑上 8080 被占用时，改这里一行就能换端口，不用重编译。
 */
#ifndef GS_CFG_H
#define GS_CFG_H

typedef struct {
    int  port;              /* 监听端口 */
    char db_rel[256];       /* 数据库文件相对路径 */
    int  session_hours;     /* 会话有效期（小时） */
    int  pbkdf2_iters;      /* 密码散列迭代次数 */
} config_t;

/* 加载配置。文件不存在则按默认值生成。成功返回 0。 */
int cfg_load(config_t *out);

/* 打印当前生效配置（启动时调用，方便排查） */
void cfg_dump(const config_t *c);

#endif /* GS_CFG_H */
