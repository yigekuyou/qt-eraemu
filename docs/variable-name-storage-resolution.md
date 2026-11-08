# 变量名字到存储解析验收

## 根因与修复边界

变量访问有两类事实：声明表负责回答“这个名字在当前段是什么类型、是否 CONST、数组长度是多少”，运行时存储负责回答普通变量的元素值。此前 `ARRAYCOPY` 直接从 `VariableStorage` 读源数组；`#DIMS CONST` 的元素只登记在 `VariableTable::m_constStrArray`，所以动态名字进入运行期存储后得到空串。私有 CONST 插值名也走了错误的运行期路径，最终形成空数组名。

修复将 `VariableTable::find` 的私有优先、全局回落规则作为统一名字解析边界：`resolveNamedElement(name, index, type, scope)` 负责 CONST 元素，`resolveNamedArraySize(name, scope)` 负责 CONST 长度；`ARRAYCOPY`、表达式 CONST provider、`VARSIZE` 都通过这两个入口，普通变量再回退到 `VariableStorage`。`evalVar` 使用当前执行段的 `ScopeId`，因此与脚本内直接访问共享同一作用域规则。CONST 标量写入仍由装载期诊断拒绝，未声明名不会静默变成 CONST 值。

## 测试矩阵

`src/eraengine/test/test_variable_storage_matrix.cpp` 是独立 CTest 目标，包含直接存储矩阵和脚本矩阵：

| 维度 | 覆盖 |
|---|---|
| 声明位置 | `ERB/GLOBAL.ERH` 全局；`ERB/A/B/C.ERB` 函数私有 |
| 声明修饰 | 字符串 `CONST`；普通数组；`DYNAMIC` 目标；整数 CONST、普通/DYNAMIC 查询边界 |
| 名字来源 | `ARRAYCOPY "NAME"` 字面量；`NAME = "NAME"` 变量；`@"%PART%_SRC"` 格式化表达式 |
| 访问方式 | 直接索引；`ARRAYCOPY`；`VARSIZE`；统一 `resolveNamedElement`/`resolveNamedArraySize` |
| 文件路径 | 顶层 `.ERH` 与嵌套 `.ERB` |
| 隔离/负向 | 私有同名优先、全局回落；错误类型、未声明名；普通/DYNAMIC 值交给运行期存储 |

`test_control_flow` 继续包含脚本级保护：CONST 标量写入诊断、Str 实参传给 Int 形参诊断、未声明名诊断，以及私有 CONST 插值名回归。前轮红色复现是 `#DIMS CONST` 动态 `ARRAYCOPY` 复制出空串、私有 CONST 插值形成空名；当前夹具要求完整复制 `g0..g2`/`l0..l2` 并要求直接访问断言为真。

## 验证记录

评审复现的两个失败都落在同一个写入边界：字符串赋值先把带声明信息的 `VariableNode` 降级为 `LhsRef`，再按当前名字解析，导致私有字符串和 REF 目标被重新绑定。修复后，`=` 与 `'= ` 的单元素字符串赋值都保留 typed AST，最终由 `ExpressionEvaluator::assignNodeValue` 与读取使用同一组访问描述符；`ARRAYCOPY` 的源/目标名字则通过 `evaluateStr` 求值。

本轮已执行两次定向验证命令：两次 `cmake --build build-debug -j4` 均成功，`test_control_flow` 均通过。第一次定向 CTest 中 `test_variable_storage_matrix` 报 `DST_NAME` 源名为空、`test_tag_print_chain` 没有按钮；第二次在修复 `handleStringAssignment` 后仍复现，因为 `'= ` 分支尚未接入 typed-node 写入。随后已补上该分支，但受 Ralph 验证命令次数限制，本轮未再次运行 CTest，不能把修复表述为已通过。

全量 CTest、示例 0/35/63、五道文档门以及 FL3.8 D-Bus 截图/像素差验收尚未在本轮重新执行；`test/fl38_face_acceptance.sh` 的存在不是实测证据。
