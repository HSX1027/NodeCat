# tests/data/ai_payloads —— AI 回复样本（**入版本库**）

## 这是什么

`build_payload`（AI 产出物入口校验）的**用例素材**。与同目录的 `.mp3` 不同，
这些文件**不是派生文件、必须入版本库**：它们是"模型真实可能吐出来的东西"的
样本，本身就是被测规格的一部分。删掉它们，`test_build_payload.cpp` 的第 6 组
会明示跳过 —— 52 项里少 6 项，而套件仍然 exit 0。

> 因此 `run_host_tests.ps1` 对这套素材**先断言目录可用再传参**：参数丢了会让
> 套件把"素材缺失"当成合法跳过（规则六），把"参数丢失"洗成"没有素材可测"。

## 文件清单与它们各自守住什么

| 文件 | 期望 | 守住的行为 |
|---|---|---|
| `dsl_ok.json` | 受理（dsl） | 合法 DSL 的基线；`strings` 表 + IO 动作 |
| `rule_ok.json` | 受理（rule） | 合法 v1 规则的基线（键序/嵌套与提示词一致） |
| `unsupported.json` | 受理（unsupported） | **合法终态**：AI 明确拒绝时**不重试**、把 `reason` 报给用户 |
| `dsl_wrapped_prose.txt` | 受理（dsl） | 前后带说明文字 + **说明里含口语花括号** `{不是 JSON 的一部分}` |
| `dsl_bad_opcode.json` | 拒绝（invalid） | 未知指令必须被**编译器**拒，且 `kind` 不得谎报为 dsl |
| `rule_bad_action.json` | 拒绝（invalid） | 越权动作必须被**规则引擎**拒，且 `kind` 不得谎报为 rule |

### `dsl_wrapped_prose.txt` 为什么值得单独一个文件

它是三个真实缺陷的最小复现，且**每一版提取器都要过它**：

1. **散文包裹**：模型经常先写"程序如下："再给 JSON（`response_format` 并非所有
   服务端都严格遵守），所以"只接受纯 JSON"是不够的。
2. **口语花括号**：说明里的 `{不是 JSON 的一部分}` 若被"数花括号配对"当成对象，
   整份程序就会被判失败 —— 而失败原因会指向模型根本没写过的片段。
   修法是**从每个候选 `{` 起真正解析一次**，让 JSON 解析器自己回答"这是不是 JSON"。
3. **说明文字里的"花括号"字样**：只数深度不看字面量的实现会在这里错位。

## 怎么加新素材

1. 放进本目录，命名体现**失败模式**而不是编号（`dsl_bad_opcode.json` 好过 `case7.json`）；
2. 在 `test_build_payload.cpp::test_assets` 的 `cases[]` 里加一行，
   写清 `file / type / want / ok`；
3. 跑 `40_tools\run_host_tests.ps1`，确认 T10 的通过数**增加**了 ——
   如果数字没变，说明素材没被读到（很可能是文件名写错，或目录参数丢了）。

## 与 Python 侧的关系

`20_simulation/ai_runtime/pet/llm_real.py` 是这条链路的**规格**：
`validate_build_payload`（三态判定）与 `_unwrap`（包裹层剥除）早已存在。
本目录的素材用来把固件侧**对齐到同一份规格** —— 两边对同一份回复必须得出同一结论。
