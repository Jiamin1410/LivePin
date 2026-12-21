# 企业级研发流程与工程规范 — Project 001 (`LivePin`)

本项目严格执行企业级软件工程生命周期（SDLC）管理，拒绝“无设计乱写、无测试交付、无边界耦合”。

---

## 1. 标准迭代研发流程 (Stage-Gate Process)

每一个里程碑（Milestone）或新特性的开发，必须严格按以下 6 个阶段推进：

1. **阶段一：需求与接口契约冻结 (Spec & Interface Freeze)**
   - 明确本阶段交付的功能点、边界条件与验收标准（对照 `01-PRD.md`）。
   - 先定义 `include/` 下的公开头文件接口契约（数据结构、错误码、线程安全约束），再写实现代码。
2. **阶段二：架构与模块设计评审 (Technical Design)**
   - 若引入新的外部依赖、跨线程通信或系统级 API，必须先补充设计说明或 ADR 记录。
3. **阶段三：模块化编码实现 (Clean Implementation)**
   - 严格遵守下述 C/C++ 编码与资源安全规范，保持单一职责，单文件代码行数原则上不超过 500 行。
4. **阶段四：编译零警告与自动化测试门禁 (Build & CTest Gate)**
   - 开启严格编译警告选项，**编译必须 0 Error、0 Warning**。
   - 核心算法与非 GUI 模块必须配套单元测试（`CTest` 100% 通过）方可进入联调。
5. **阶段五：性能与资源泄漏审计 (Performance & Resource Audit)**
   - 核查 GDI 句柄、USER 句柄、DWM Thumbnail 句柄、COM 引用计数、内存 Working Set 是否符合 PRD 红线指标（关闭贴纸/画中画后句柄与内存必须完整回落，零泄漏）。
6. **阶段六：代码审查与规范化版本提交 (Code Review & Git Commit)**
   - 执行 `git diff` 自审，确保无调试残留代码、无硬编码密钥或绝对路径，按 Conventional Commits 规范提交并打里程碑 Tag。

---

## 2. C / C++ 企业级编码铁律

1. **编译警告即错误**：
   - CMake 统一启用 `-Wall -Wextra -Wpedantic`（发布门禁视同 `-Werror`），禁止通过强转掩盖潜在截断或未初始化隐患。
2. **系统句柄与内存 100% RAII / 确定性释放**：
   - 任何 `HDC`、`HBITMAP`、`HWND`、`HTHUMBNAIL`、`HINTERNET`、`HANDLE` 及 DirectX/WIC COM 接口指针，**严禁裸露跨函数手动释放**，必须使用轻量级确定性包装器（如 `UniqueHandle` / `ComPtr`）或在纯 C 模块中使用单一出口 `cleanup:` 标签统一销毁。
3. **Unicode 与编码统一**：
   - 源码统一无 BOM `UTF-8`（编译开启 `-finput-charset=UTF-8 -fexec-charset=UTF-8`）。
   - Windows API 调用强制定义 `UNICODE` 与 `_UNICODE`，全面使用宽字符 `*W` 接口（如 `CreateWindowExW`, `OpenClipboard` + `CF_UNICODETEXT`），内部跨模块业务字符串统一使用 `UTF-8`，通过标准转换层互转，杜绝中文路径或中文剪贴板乱码。
4. **错误处理规范**：
   - 严禁吞掉 Win32 `BOOL` / `HRESULT` 返回值！所有关键系统调用必须检查返回值并记录结构化诊断日志（包含模块名、API 名称、`GetLastError()` / `HRESULT` 十六进制码）。
   - 禁用跨模块边界的 C++ 异常（编译可配合清晰的状态码 / `Result<T, ErrorCode>` 模式），保持与 C 语言一致的可预测控制流与极小二进制体积。
5. **命名约定**：
   - 类型 / 结构体 / 类名：`PascalCase`（如 `PipWindow`, `GifFrameBuffer`）
   - 函数 / 方法名：`snake_case`（纯 C 算法层，如 `gif_quantize_frame`）或 `PascalCase`（C++ 服务层，模块内统一）
   - 常量 / 枚举值：`kPascalCase` 或 `LIVEPIN_UPPER_SNAKE_CASE`
   - 成员变量：统一 `m_` 前缀或尾下划线 `_`（全仓统一采用尾下划线 `member_`）

---

## 3. Git 版本控制与提交规范

- **分支策略**：
  - `main`：始终保持可编译、所有测试通过的稳定基线。
  - `feat/<milestone-or-feature>`：特性开发分支（如 `feat/m0-scaffold`, `feat/m1-selector`, `feat/m2-live-pip`），通过全部质量门禁后合并入 `main`。
- **提交信息规范 (Conventional Commits)**：
  - `feat(pip): implement DWM thumbnail live region projection`
  - `feat(gif): add dirty-rect delta quantizer and CF_HDROP clipboard writer`
  - `feat(sticky): integrate ONNX Runtime C API lazy loader for offline OCR`
  - `fix(dpi): align physical cursor coordinates across mixed-DPI monitors`
  - `test(table): add unit tests for borderless table row-column clustering`
  - `docs(adr): record tech stack evaluation in ADR-001`
  - `chore(build): configure CMake targets and CTest runner`
