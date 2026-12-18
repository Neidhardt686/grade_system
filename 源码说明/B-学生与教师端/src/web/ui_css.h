/* ui_css.h - 界面设计系统的样式与脚本（由 C 直接输出，不依赖任何前端构建） */
#ifndef GS_UI_CSS_H
#define GS_UI_CSS_H

/* 完整样式表，含浅色/深色两套令牌。版本号变化时浏览器缓存自动失效。 */
const char *ui_css(void);

/* 极少量交互脚本：主题切换、移动端抽屉、演示账号一键填入。 */
const char *ui_js(void);

/* 资源版本号，作为 /assets 下样式与脚本的缓存指纹。改样式必须同步改这里。 */
#define UI_ASSET_VERSION "14"

#endif /* GS_UI_CSS_H */
