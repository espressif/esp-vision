# ESP Vision Libs 实板测试

使用外部组件消费者的 `target` 配置从已安装的 Libs 归档构建本应用。编译与安装指纹记录在 `candidate-installation.json`。由板卡操作者确认烧录布局。

P4 运行 L1、L2，S3 与 S31 运行 L1。L2 还需板载 PSRAM，并启用传统特征、条码和 PNG 解码。测试前核对芯片、控制台接口、Flash 容量、引导程序及既有分区布局。记录板卡、app 指纹与串口日志。

使用下列命令生成验收回执。S3 和 S31 省略 L2。

```sh
python3 tools/ci/check_native_target_log.py console.log --cases L1 L2 --junit native-target.xml
```
