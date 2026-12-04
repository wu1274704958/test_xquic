# mqas 开发注意事项

- 排查 IETF QUIC 空闲超时或设计保活时，检查当前 lsquic 版本的 PING 调度条件。在 `third_party/lsquic/src/liblsquic/lsquic_full_conn_ietf.c` 中，非零 `es_ping_period` 还需要连接上存在至少一条非特殊 stream，才能安排常规 PING 定时器。连接建立后如果要长时间等待业务创建 stream，需要明确处理这段空闲生命周期。
- `es_idle_timeout` 的单位是秒，默认值为 30 秒。当前 IETF QUIC 实现将非零 `es_ping_period` 用作启用条件，实际 PING 间隔取协商后空闲超时的一半。修改配置前应核对具体 QUIC 版本的实现。
- 通过 Relay 承载 P2P 时，分别检查客户端到 Relay 的外层 QUIC 连接和两个 peer 之间的内层 QUIC 连接。外层 PING 不会重置内层连接的空闲计时；Relay 客户端的 probe 定时器在配对探测完成后停止。
- 验证保活时覆盖连接建立后暂不创建业务 stream、超过空闲超时后再通信的场景。排查断连时结合连接关闭状态和 PING 日志，确认发生超时的具体连接。
