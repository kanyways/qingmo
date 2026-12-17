# 图表示例（Mermaid）

青墨内置纯 Qt 离线 Mermaid 渲染引擎，支持 **流程图 / 图（flowchart、graph）**、**时序图（sequenceDiagram）**、**状态图（stateDiagram）**、**类图（classDiagram）**、**饼图（pie）**、**甘特图（gantt）**、**实体关系图（erDiagram）**、**用户旅程图（journey）**、**Git 提交图（gitGraph）** 与 **思维导图（mindmap）**，不依赖浏览器、Node.js 或网络。

## 流程图

```mermaid
flowchart TD
    A[开始] --> B{输入是否有效}
    B -->|是| C[处理数据]
    B -->|否| D[提示错误]
    C --> E([完成])
    D --> E
    C -.-> F[记录日志]
```

## 时序图

```mermaid
sequenceDiagram
    participant U as 用户
    participant E as 编辑器
    participant R as 渲染器
    U->>E: 输入 Markdown
    E->>R: 解析 mermaid 代码块
    R-->>E: 返回图表图片
    E-->>U: 实时预览
    Note over E,R: 纯 Qt 离线绘制
```

## 状态图

```mermaid
stateDiagram-v2
    [*] --> 草稿
    草稿 --> 编辑中: 开始输入
    编辑中 --> 已保存: Ctrl+S
    已保存 --> 编辑中: 继续修改
    编辑中 --> [*]: 关闭
```

| 图元素 | 代码位置 |
| --- | --- |
| stateDiagram-v2 示例（文档示例，无代码写入点，默认值说明） | 见上方代码块 |

## 类图

```mermaid
classDiagram
    class Document {
        +String path
        +save()
        +render()
    }
    class Renderer {
        +renderMarkdown()
    }
    class DiagramRenderer {
        +renderMermaid()
    }
    Document --> Renderer
    Renderer <|-- DiagramRenderer
```

## 饼图

```mermaid
pie title 图表类型占比
    "流程图" : 40
    "时序图" : 30
    "状态图" : 15
    "类图" : 10
    "饼图" : 5
```

## 甘特图

```mermaid
gantt
    title 文档发布计划
    dateFormat YYYY-MM-DD
    axisFormat %m-%d
    section 准备
      提纲整理 :done, a1, 2024-05-01, 3d
      资料收集 :active, a2, after a1, 5d
    section 发布
      撰写与校对 :crit, a3, 2024-05-09, 2024-05-18
      发布 :milestone, m1, 2024-05-20, 0d
```

## 实体关系图

```mermaid
erDiagram
    AUTHOR ||--o{ BOOK : writes
    BOOK ||--|{ CHAPTER : contains
    AUTHOR {
        int id PK
        string name "作者姓名"
    }
    BOOK {
        int id PK
        int author_id FK
        string title "书名"
    }
```

## 用户旅程图

```mermaid
journey
    title 阅读一篇文档
    section 打开
      选择文件: 5: 用户
      加载预览: 4: 编辑器, 渲染器
    section 阅读
      浏览目录: 4: 用户
      查看图表: 5: 渲染器
```

## Git 提交图

```mermaid
gitGraph
    commit id: "init" msg: "初始化"
    branch feature
    commit id: "f1" msg: "新功能"
    checkout main
    merge feature id: "m1" tag: "v1.0"
    commit id: "fix" msg: "修复问题"
```

## 思维导图

```mermaid
mindmap
  root((青墨))
    编辑
      实时预览
      大纲与目录
    图表
      Mermaid
      数学公式
    导出
      PDF
      HTML
```
