[README.md](https://github.com/user-attachments/files/36532803/README.md)
# 学生成绩管理系统（C 语言课程设计）

> 基于 **C11** 的三角色（学生 / 教师 / 管理员）教务成绩管理网站，纯 C 语言实现，无任何第三方库依赖。

## 项目简介

本项目是 C 语言程序设计课程的小组作业，借助 AI 辅助完成架构设计与编码。系统面向高校教务场景，实现三类角色的差异化功能：

- **学生端**：成绩查询（含课程均分对照）、绩点与班级/专业/年级三级排名、学业分析、个人中心
- **教师端**：任课课程、成绩录入（含补考/重修）、班级成绩统计、Excel/CSV 批量导入
- **管理端**：账号、班级、课程、名册、选课、日志审计、系统设置、数据库备份

## 技术栈与特色

| 项目 | 说明 |
|---|---|
| 语言 | C11（`gcc -std=c11 -O2 -Wall -Wextra`) |
| HTTP 服务器 | 纯 WinSock 手写 HTTP/1.1，无第三方库 |
| 数据库 | 动态加载 Windows 自带 `winsqlite3.dll`，无需分发库文件 |
| 密码安全 | PBKDF2-HMAC-SHA256 十万次迭代 + 随机盐 + 常量时间比较 |
| Excel 导入 | 自研 ZIP 读取 + RFC 1951 DEFLATE 解压 + xlsx/csv 解析 |
| 安全 | 统一 RBAC 鉴权 + CSRF 防护，仅监听 127.0.0.1 |

代码规模约 **10985 行**（`src/` 下 54 个 .c/.h 文件）。

## 快速开始（无需编译，直接运行）

### 方式一：直接运行已编译程序（推荐）

1. 环境要求：**Windows 10 及以上**（需系统自带 `C:\Windows\System32\winsqlite3.dll`）
2. 双击 `启动成绩管理系统.bat`，或直接双击 `GradeSystem.exe`
3. 浏览器会自动打开 `http://127.0.0.1:8080/`

### 演示账号

| 角色 | 账号 | 密码 |
|---|---|---|
| 管理员 | `admin` | `admin123` |
| 教师 | `T2001` | `123456` |
| 学生 | `20210101` | `123456` |

> 已附带演示数据库 `grade.db`（30 名学生、3 名教师、12 门课程、133 条成绩）。想从空库开始，删除 `grade.db` 后重启即可自动重建演示数据。

## 从源码编译

需要 MinGW-w64 gcc 在 PATH 中，然后双击 `编译.bat`（脚本已逐个列出源文件）。

```bash
# 等价的手动编译命令
gcc -std=c11 -O2 -Wall -Wextra \
    -Isrc -Isrc/util -Isrc/data -Isrc/domain -Isrc/web -Isrc/import \
    -o GradeSystem.exe \
    src/main.c src/util/*.c src/data/*.c src/domain/*.c \
    src/import/*.c src/web/*.c \
    -lws2_32 -ladvapi32 -lshell32
```

## 目录结构

```
├── GradeSystem.exe            可直接运行的程序
├── grade.db                   演示数据库（SQLite）
├── config.ini                 端口 / 数据库路径 / 会话时长 / 迭代次数
├── 启动成绩管理系统.bat        打开程序并访问浏览器
├── 编译.bat                   从源码重新构建
├── src/                       全部源码（54 个 .c/.h）
│   ├── core/ util/            字符串缓冲、配置、密码散列、时间戳
│   ├── data/                  SQLite 动态加载与封装
│   ├── domain/                绩点计算、成绩写入
│   ├── import/                自研 zip + inflate + xlsx/csv 解析
│   └── web/                   手写 HTTP、路由、会话、页面
├── 源码说明/                   按 A/B/C 三人分工归档的源码与文件清单
├── docs/
│   ├── 使用手册.html          面向使用者的操作说明
│   └── 技术文档.md            架构、模块、ADR、测试记录、已知限制
├── tools/                     解析层对拍工具（可选）
└── 学生成绩管理系统实验报告.docx  课程设计实验报告
```

## 小组成员分工

| 模块 | 负责内容 | 文件数 | 行数 | 负责组员 |
|---|---|---|---|---|
| A 基础与规则 | main.c + util/ + data/ + domain/ | 25 | 2499 | 黄裕淋 |
| B 学生与教师端 | HTTP/路由/会话/两端页面 | 14 | 4183 | 陈炳杰 |
| C 管理端与导入 | 管理后台 + Excel/CSV 导入 | 15 | 4303 | 张家傲 |

## 已知限制

- 单线程、无并发，适合本机单人使用
- 无分页，数据量大时页面会很长
- Excel 只认 `.xlsx`（`.xls` 需先另存为），单次上限 8MB / 1000 行
- 手机端宽表格需横向滑动

详见 `docs/技术文档.md` 第 9 节。
