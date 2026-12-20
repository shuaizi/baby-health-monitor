# 空气质量模块与消费级监测仪对板载发热温湿度偏差的常规处理

范围：VOC / 甲醛 / eCO2 一类多合一 UART 模块，以及 Sensirion、Bosch、ScioSense 的集成说明，对照青萍、Awair、Airthings、AirGradient 的公开材料。本仓库五合一模块目前原样上报温度，见 `esp-base/README.md`（`baby_temperature_celsius`：“no compensation applied”；并写明协议警告 PCB / 系统发热会影响温度和湿度）。公开网页上没有找到与该 12 字节、帧头 `0x2C`、反码负温度协议逐字对应的厂商说明书，因此下面不把任何一家的校正步骤说成“该模块的指定算法”。

## 多合一 / TVOC 模块厂商如何说明板载发热，以及他们建议怎么改

### Takeaway

主流气体模块厂商把“温度偏高”写成传感器测到的是板子局部温度，不是房间空气温度；建议先拉开热源，再在整机稳态下用外部参考减掉剩余偏移。只减温度不够，相对湿度要按绝对湿度近似不变一起改。恒定功耗可以用一个固定偏移；Wi-Fi、屏幕、充电这类会开关的热源要单独建偏移槽，而不是只在无线电空闲时采一次样。

### Cited Findings

- Bosch BME680 数据手册脚注：片内温度取决于 PCB 温度、传感器自热和环境温度，并且通常高于环境温度。25 °C 典型绝对精度 ±0.5 °C，0–65 °C 为 ±1.0 °C；该精度描述的是片内温度，不是房间气温。 — [BME680 datasheet, BST-BME680-DS001-09](https://resources.ampheo.com/static/datasheets/bosch-global/bme680.pdf)
- Bosch 写明 BSEC 的用途包括计算设备外部的环境温度和环境相对湿度。主机可能还要提供供电电压、充电状态或屏幕状态，用来补偿主机自热。 — [BME680 integration guide；PDF 内文编号为 BST-BME680-AN009-45，日期 2017-11-16](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- 同一份 Bosch 集成说明第 2.6 节：板子上的 MCU、Wi-Fi、显示屏等使板温高于环境；绝对含水量近似不变，所以板上相对湿度低于房间。负载近似恒定时，把温度偏移交给 BSEC，库会从温度里减掉它，并同时修正湿度。示例是 `bsec_iot_init(..., 5.0f, ...)`，即减去 5 °C。传感器本身被描述为准确测到了它所在位置的温度。 — [同上，第 2.6 节](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- Bosch 论坛回复：若已知道 PCB 自热造成的温度偏移，应把该偏移作为 heat source 输入，温度仍用传感器读数，不必再把环境温度送进 BSEC。Arduino 库对应函数是 `setTemperatureOffset()`。 — [Bosch community: ambient temperature compensation](https://community.bosch-sensortec.com/mems-sensors-forum-jrmujtaw/post/bme680-ambient-temperature-compensation-EqCd0YSdfWsFh7U)；[BSEC_INPUT_HEATSOURCE](https://community.bosch-sensortec.com/mems-sensors-forum-jrmujtaw/post/bsec-input-heatsource---how-to-define-SGtMbROAN1AdcJ8)
- BSEC 输入表：`BSEC_INPUT_HEATSOURCE` 从 `BSEC_INPUT_TEMPERATURE` 中减去，以得到传感器自热补偿后的温度；另外还有 heat source 2–5。`BSEC_INPUT_HUMIDITY` 注明相对湿度强烈依赖它所对应的温度，可能需要换算到设备外部温度。 — [同上集成说明输入表](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- Sensirion SGP 设计指南：SGP4x 气敏元件是温控的，元件本身不表现温度依赖性；但周围材料的放气随温度升高，背景信号变大。应把气体传感器放在设备最冷处。文中点名的最大热源是 CPU、显示屏、Wi-Fi 模块和电池。这是对气体通道的布置要求，不是温度计偏移公式。 — [SGP Design-In Guide](https://cdn.soselectronic.com/productdata/36/3b/5a915d37/sgp40-sgp40-d-r4.pdf)
- SGP40 的片上湿度补偿是气体原始信号的补偿：测量命令里要带上当前相对湿度和温度；两者都用默认值（50 %RH、25 °C）时该功能关闭。它不输出经过板热修正的环境温度。 — [SGP40 datasheet](https://sensirion.com/media/documents/296373BB/6203C5DF/Sensirion_Gas_Sensors_Datasheet_SGP40.pdf)
- Sensirion 温湿度设计指南：靠近传感器的外部热源会造成温度偏高、相对湿度偏低。极端例子是 90 %RH 时，1 °C 偏差对应湿度信号偏差 5 %RH。热传导主要经 PCB，缓解办法是拉开距离、铣槽或蚀刻狭缝、减薄铜连接，或把传感器装在柔性板上。设计再好也可能留下残余自热，可用算法补偿；温度补偿之后还必须补偿 RH。充电和高功耗模式（例如最高屏幕亮度）会加大自热。指南同时写明：盛思锐给出的精度是独立传感器的精度，整机精度由设计导入决定。 — [Humidity and Temperature Design Guide](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)；中文同文 [温湿度传感器设计指南](https://sensirion.com/media/documents/3A740281/66681D22/Sensirion_Temperature_Sensors_Design_Guide_Chinese.pdf)
- Sensirion SEN5x：出厂已补偿模块自身自热。装进整机后，其他元件的热耦合和自热可能要求改补偿。稳态下把设备和参考温度计放在一起，有偏移就用 I2C `0x60B2` 写入 offset。补偿式为 `T_Ambient_Compensated = T_Ambient + (slope * T_Ambient) + offset`。机械指南点名微控制器、电池、Wi-Fi、显示屏会再加一个温度偏移；算法能处理一部分额外加热，但偏移过大时期望性能下降，因此应让 SEN5x 远离内部热源，并放在热源下方，避免热对流烘到传感器。默认补偿工况是：模块放在木桌上，远离其他热源，且没有明显气流。 — [SEN5x datasheet](https://sensirion.com/media/documents/6791EFA0/62A1F68F/Sensirion_Datasheet_Environmental_Node_SEN5x.pdf)；[Engineering Guidelines](https://sensirion.com/media/documents/25AB572C/62B463AA/Sensirion_Engineering_Guidelines_SEN5x.pdf)；[Mechanical Design and Assembly Guidelines](https://sensirion.com/media/documents/546FBC5B/61E9586E/Sensirion_Mechanical_Design_and_Assembly_Guidelines_SEN5x.pdf)；[Temperature Acceleration and Compensation Instructions](https://sensirion.com/media/documents/9B9DE2A7/61E957EB/Sensirion_Temperature_Acceleration_and_Compensation_Instructions_SEN.pdf)
- Sensirion SEN6x 应用笔记：模块自身已补偿，装进整机仍要按该整机重调 STAR。先做机械热设计，再做算法；建议过温小于 5 °C 再进入温度补偿。过温越大，器件之间的差异越大。废热使传感器测到高于环境的 `T_RAW`，STAR 减去该差。相对湿度由原始湿度、原始温度和补偿后温度自动重算，不要再单独补偿湿度。多种功耗模式（低功耗、屏幕开关、Wi-Fi 开关、风扇）可用最多 5 个热源槽，每槽有 offset、可选 slope 和时间常数；槽 0 通常补偿基础自热，其余槽给屏幕等额外热源。 — [SEN6x Temperature Acceleration and Compensation Instructions](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- ScioSense APC1（颗粒物 + VOC + 温湿度，UART 9600 8N1）在模块级做了温湿度补偿，寄存器同时给出 `T-comp` / `RH-comp` 和 `T-raw` / `RH-raw`。数据手册写明 `T-comp` 只在脱离主机、按指定朝向单独工作时有效。主机额外发热时要再做系统级补偿：在典型工作温度的稳态下，用外部参考（示例是装在柔性箔上的 ENS210）对 `T-comp` 而不是 `T-raw` 求平均差，再减掉该偏移。示例为系统 25 °C、参考 21 °C，即再减 4 °C。温度偏移非零时，相对湿度必须再做与温度偏移相关的修正；抽出的公式是 Magnus 形式，`T ≥ 0 °C` 时系数为 7.5 和 237.3。PDF 文本抽取丢失了公式上下标，操作数顺序应以原 PDF 公式为准，这里不重建。 — [APC1 datasheet](https://www.sciosense.com/wp-content/uploads/2024/07/APC1-Datasheet.pdf)
- 炜盛 ZPHS01B / ZPHS01C 是多合一空气质量模组（含温湿度，UART 9600），温度精度写为 ±0.5 °C，湿度 ±3 %RH，首次上电预热超过 3 分钟。已查阅的英文手册给出量程和精度，没有给出板热偏移的测量步骤或湿度连带修正。 — [ZPHS01B manual](https://www.winsen-sensor.com/d/files/air-quality/zphs01b-english-version1_3.pdf)；[ZPHS01C manual](https://www.es.co.th/Schemetic/PDF/ZPHS01C.PDF)
- 汇文 MMD1013C 的 9 字节帧以 `2C E4` 开头，内容是 TVOC、HCHO、CO2，不含温湿度，也没有板热校正说明。这与本仓库旧 TVOC301 帧头一致，不是当前五合一帧。 — [MMD1013C datasheet v1.3](https://www.huiwen-sensor.com/uploads/42373/files/MMD1013C-Datasheet-v1.3.pdf?rnd=314)

### Inferences

- 1–2 °C 的偏高落在这些厂商用“固定偏移”处理的量级之内：Bosch 示例是 5 °C，ScioSense 示例是 4 °C，SEN6x 建议先把过温控制在 5 °C 以内再补偿。这不等于 1–2 °C 可以用一个出厂常数覆盖所有工况。
- 对本仓库这种只上报原始温湿度、协议只警告发热的 UART 模块，厂商常规做法是主机侧补偿。模块手册里的 ±0.5 °C 不能直接当成房间气温精度。

### Gaps

- 没有找到本仓库五合一协议的公开文本，因此不知道该模块除了警告之外是否还指定了偏移量、预热时间或湿度公式。
- 炜盛手册未写板热校正，不能据此说他们禁止校正，也不能说他们推荐某个偏移。
- SGP40 的“湿度补偿”容易和温度计校正混名；公开文档把它定义为气体原始信号的输入，不是环境温度输出。

## 消费级 IAQ 监测仪如何把温度和传感板热分开或校正

### Takeaway

公开材料里，青萍承认机身发热会影响温湿度，并声称用内部第二颗温度传感器，加上屏幕亮度、CPU 负载和充放电状态做补偿；充电期间仍明确说温度不能代表环境。Awair 公布的是 SHT31 芯片精度，并写明温度传感器不能再校准。Airthings 公布的是整机温度精度和摆放要求，没有描述板热算法。AirGradient 室内机把 SHT41 直接暴露在环境空气中，默认用原始值；室外机传感器在壳内，用单独发表的温度公式和湿度公式。

### Cited Findings

- 青萍空气检测仪英文经销商 FAQ：设备自身发热确实影响温湿度；青萍有内置补偿算法，并称因此显示值是准确的。同一份 FAQ 的内部测试范围是温度 ±0.8 °C、湿度 ±8 %，条件是开机后在无风环境放置 30 分钟。经销商声明不对外保证精度范围。 — [Smart Air, FAQs for Air Quality Monitors](https://smartairfilters.com/wordpress/wp-content/uploads/sites/16/2022/07/FAQs-for-Air-Quality-Monitors.pdf)
- 苏宁上的青萍 CGS1 产品问答写得更具体：除屏幕背面条形槽里测外部温湿度的传感器外，内部还有一颗温度传感器，用来估计机身内部温度对表面温度的影响；算法按屏幕亮度、CPU 负载、电池充放电补偿温度和湿度。该页内部测试写成温度 ±0.5 °C、湿度 ±5 %，同样要求无风静置 30 分钟。这与上面经销商 FAQ 的 ±0.8 °C / ±8 % 不是同一组数字，不能合并成一个产品指标。 — [苏宁 CGS1 产品页问答](https://product.suning.com/0000000000/12114311521.html)
- 青萍用户手册：充电时机身变热，充电期间温湿度不能准确反映环境，充电结束后 30 分钟才恢复。 — [Qingping user manual, Smart Air 转载](https://smartairfilters.com/wordpress/wp-content/uploads/sites/16/2023/07/User-manual.pdf)
- 青萍温湿度气压计说明书（CGP 系列，不是空气检测仪）同样写：充电中机身升温，期间温度不能反映环境，充电结束 30 分钟后才可以；手持时人体温度也会影响读数。 — [青萍温湿度气压计说明书 PDF](https://iotx-link-market.oss-cn-hangzhou.aliyuncs.com/V1Pw85WpC2sTKxgx)
- 极果拆机文章称青萍空气检测仪的 SHT30 在屏幕背面，远离主板和电池，经透气孔与外界相通，以避免主板和电池发热造成温湿度不准。这是媒体拆机描述，不是青萍数据手册。 — [极果拆机](http://www.jiguo.com/article/article/68376.html)
- Awair 支持文档：Element 温度和湿度都来自 Sensirion SHT31；温度范围 0–90 °C，分辨率 0.015 °C，精度 ±0.2 °C；湿度精度 ±2 %RH。传感器由厂家预校准，再在受控腔里做批次测试。温度读数不准时，官方写明温度传感器不能重新校准，并询问是否使用原装电源。 — [Awair Element sensor accuracy](https://support.getawair.com/hc/en-us/articles/360060843933-Technical-Accuracy-of-Awair-Element-Sensors)；[Wrong Temperature Readings](https://support.getawair.com/hc/en-us/articles/4411276801431-Wrong-Temperature-Readings)
- Awair 摆放说明要求前后至少两英寸净空以保证气流，避免阳光直射和少气流的角落；没有描述热偏移算法。工作条件 −10 °C 至 50 °C、10–80 %RH。 — [Placing and Caring for Awair Element](https://support.getawair.com/hc/en-us/articles/360038743694-Placing-and-Caring-for-Awair-Element)
- Airthings View：采样间隔 5 分钟；温度分辨率 0.1 °C；温度精度 ±0.5 °C（25 °C）以及 0–65 °C 范围内 ±1.0 °C。 — [View specifications](https://help.airthings.com/en/articles/5367247-view-specifications)
- Airthings Wave Plus 帮助中心把温度精度写成 ±1 °C，湿度 ±3 %，同样 5 分钟采样；供电为 2 节 AA。手册把温度、湿度、气压列为约 5 分钟即可用的传感器，CO2 和 VOC 需要约 7 天适应。摆放要求离窗、门、风口至少 1 米，并放在呼吸高度。公开页面没有描述内部热补偿算法。 — [Wave Plus sensor accuracy](https://help.airthings.com/en/articles/6320631-wave-plus-sensor-accuracy)；[Wave Plus manual](https://www.airthings.com/manuals/wave-plus)；[Where to place your device](https://help.airthings.com/en/articles/16774555-where-to-place-your-device)
- AirGradient：室内 ONE 的温湿度传感器直接接触环境空气，一般不必校准；需要时在仪表盘用自定义比例和偏移。室外 Open Air 的温湿度来自 Plantower PMS5003T 模块内部、位于外壳中，气流和积热会使原始值偏离环境。他们用超过 20 万个温度点拟合，且只适用于 Open Air：10 °C 以下 `T = Traw × 1.327 − 6.738`，10 °C 以上 `T = Traw × 1.181 − 5.113`；`RH = RHraw × 1.259 + 7.34`，超过 100 % 则封顶。ONE 和 Open Air Max 使用独立的 Sensirion SHT41，原始值即上报值，不套这组室外公式。固件把原始数据送到服务器，校正在服务器侧，原始值仍保留。 — [Temperature/Humidity calibration](https://www.airgradient.com/documentation/kb/temphum-sensor-calibration)；[Calibration algorithms](https://www.airgradient.com/documentation/kb/kb-diy-calibration-algorithms/)；[Calibration and data processing](https://www.airgradient.com/blog/airgradient-calibration-and-data-processing/)

### Inferences

- Awair 公布的 ±0.2 °C 与 SHT31 数据级精度同量级。盛思锐设计指南明确说这不是整机精度。Awair 页面没有说明他们是否在芯片读数之外再减板热，因此不能把 ±0.2 °C 理解成相对房间气温的整机误差，也不能断言他们没有补偿。
- Airthings 电池供电、5 分钟采样，连续无线电发热应小于一直连着 Wi-Fi 的 ESP32 板，但帮助中心没有把精度归因于这一点。
- 青萍“有补偿”和“充电后仍要等 30 分钟”同时成立：补偿处理的是正常运行时的可建模发热，不是充电这一段更高、更不稳定的热。

### Gaps

- 没有找到 Awair 或 Airthings 描述传感器相对主板位置、或温度偏差如何换算湿度的官方文本。
- 青萍两组内部测试数字来自经销商 FAQ 和零售页问答，不是同一份带型号和日期的数据手册；第二颗内部温度传感器的说法目前只见于苏宁产品问答。
- 什么值得买上的用户帖称青萍 Lite 温度可高出数度、充电时湿度偏差很大。这是单篇用户观察，不能当作产品规格。 — [什么值得买用户帖](https://post.smzdm.com/p/a25d9eqn/)

## 温度偏高 1–2 °C 时相对湿度偏多少，厂商改 T 时是否改 RH

### Takeaway

板子把传感器附近空气加热、又没有增加水汽时，报告的相对湿度偏低。盛思锐给出的数量级是：90 %RH 下 1 °C 对应约 5 %RH。用他们公布的恒定绝对湿度公式，在 25 °C、传感器读数 50 %RH 时，1 °C 偏高大约对应相对湿度偏低 3 个百分点，2 °C 大约偏低 6 个百分点。Bosch、ScioSense 和 Sensirion SEN6x 都在改温度时改湿度；SEN6x 明确禁止在温度已经补偿后再单独补一次湿度。这与 SHT1x 数据手册里大约 0.12 %RH/°C 的湿度元件温度系数不是同一件事。

### Cited Findings

- 盛思锐：外部热源使温度读数升高、RH 读数降低；90 %RH 时 1 °C 对应湿度偏差 5 %RH。温度的后续补偿还要求补偿 RH。 — [Design Guide](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)
- 盛思锐《Humidity Sensors at a Glance》：下面的关系只在绝对湿度不变时成立（例如封闭系统）。样本代码为 `RH2 = RH1*exp(4283.78*(T1-T2)/(243.12+T1)/(243.12+T2))`。正文系数写成 17.62，分母常数一处为 243.12 °C（与 17.62×243.12 = 4283.78 一致）。 — [Humidity Sensors at a Glance](https://sensirion.com/media/documents/A419127A/6836C0D2/Sensirion_AppNotes_Humidity_Sensors_at_a_Glance.pdf)
- SEN6x：相对湿度不需要用户再补；STAR 用原始湿度、原始温度和补偿后温度，按上述应用笔记的公式自动调整。绝对湿度视为不变，相对湿度是绝对湿度与温度的函数。 — [SEN6x compensation note，第 1.5 节](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- Bosch：绝对水量近似不变，所以板上 RH 低于房间；交给 BSEC 的温度偏移会同时用于修正湿度。 — [集成说明第 2.6 节](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- ScioSense：相对湿度按定义是温度依赖信号，温度偏移不为零时必须做与该偏移相关的湿度修正；系数为 7.5 和 237.3（`T ≥ 0 °C`）。 — [APC1 datasheet 第 9.3.2.2 节](https://www.sciosense.com/wp-content/uploads/2024/07/APC1-Datasheet.pdf)
- 旧款 SHT1x 另有一条湿度信号的温度补偿：相对 25 °C，大约 0.12 %RH/°C（在 50 %RH）。加热器说明写得更直接：加热后温度上升、相对湿度下降，露点应保持不变；加热后的温度是加热元件的温度，不是环境温度。加热器可使传感器比环境高 5–10 °C，不适用于持续加热。 — [SHT1x datasheet](https://sensirion.com/media/documents/BD45ECB5/61642783/Sensirion_Humidity_Sensors_SHT1x_Datasheet.pdf)
- 青萍经销商 FAQ 把补偿说成同时消除发热对温度和湿度的影响。苏宁 CGS1 问答写的是对温度和湿度数值都做补偿。两处都没有公布公式。 — [Smart Air FAQ](https://smartairfilters.com/wordpress/wp-content/uploads/sites/16/2022/07/FAQs-for-Air-Quality-Monitors.pdf)；[苏宁 CGS1](https://product.suning.com/0000000000/12114311521.html)
- AirGradient 室外公式把 RH 做成独立的线性式 `RHraw × 1.259 + 7.34`，不是盛思锐那条指数式；室内 SHT41 默认不改。 — [Calibration algorithms](https://www.airgradient.com/documentation/kb/kb-diy-calibration-algorithms/)

### Inferences

- 下列数字不是厂商实测表，而是把传感器状态代入盛思锐样本代码后的计算结果。设环境 25 °C，传感器因发热高 1 °C 或 2 °C，绝对湿度不变，则传感器报告的 RH 偏低，环境 RH 约为：

  | 传感器报告的 RH | +1 °C 时环境 RH | 偏低 | +2 °C 时环境 RH | 偏低 |
  | --- | --- | --- | --- | --- |
  | 40 % | 42.4 % | 2.4 个百分点 | 45.0 % | 5.0 个百分点 |
  | 50 % | 53.1 % | 3.1 个百分点 | 56.3 % | 6.3 个百分点 |
  | 60 % | 63.7 % | 3.7 个百分点 | 67.5 % | 7.5 个百分点 |
  | 90 % | 95.5 % | 5.5 个百分点 | 公式结果超过 100 % | — |

  90 %RH、+1 °C 的 5.5 个百分点与设计指南“约 5 %RH”同量级。同一 50 %RH 读数下，环境 20 °C 时 1 °C 约偏低 3.2 个百分点，30 °C 时约 2.9 个百分点，对室温不很敏感，对 RH 本身更敏感。
- 只把温度减 1–2 °C、湿度原样上报，会留下大约数个百分点的“偏干”。若模块内部已经按补偿后温度重算过 RH，主机再套一次指数修正会矫枉过正。SEN6x 因此写明不要单独再补 RH。本仓库模块目前温度和湿度都未补偿，若主机开始减温度，按上述厂商做法应同时重算 RH。
- SHT1x 的 0.12 %RH/°C 是湿度元件在真实温度偏离 25 °C 时的系数。用它处理 1–2 °C 板热，只会动大约 0.1–0.2 %RH，比恒定绝对湿度公式小一个数量级，不能代替板热修正。

### Gaps

- 没有本模块湿度元件的型号，无法判断它输出的 RH 是加热点的局部 RH，还是已经用某个内部温度补偿过。
- ScioSense 公式的上下标在文本抽取中丢失，不能在没有原 PDF 版式的情况下逐项复写。
- 若偏差来自校准或气流，而不只是“同一团空气被加热”，恒定绝对湿度假设不成立。AirGradient 室外机使用另一套经验公式，说明外壳场景不能默认只用 Magnus 式。

## 对 ESP32 空气监测仪，哪些修正算常规做法

### Takeaway

厂商材料里反复出现、且被写成应先做的，是把温湿度元件从 MCU、无线电、加热型气体传感器和充电路径上热隔离开，必要时用柔性板或独立 SHT。剩余的、近似恒定的 1–2 °C，常规做法是稳态下相对参考温度计取一个偏移，写入固件或模块补偿寄存器，并按绝对湿度不变重算 RH。Wi-Fi 开关不应靠“只在空闲时采样”来解决；SEN6x 把 Wi-Fi 开关建成单独热源槽。固定偏移覆盖不了充电和亮屏。

### Cited Findings

- 机械隔离优先于系数：SEN6x 要求先按机械指南优化，过温小于 5 °C 再做温度补偿。SEN5x 机械指南要求远离微控制器、电池、Wi-Fi 和显示屏。温湿度设计指南建议铣槽、减铜、柔性 PCB，并让传感器暴露在环境空气中、避开已被电子元件加热的气流。 — [SEN6x note](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)；[SEN5x mechanical guidelines](https://sensirion.com/media/documents/546FBC5B/61E9586E/Sensirion_Mechanical_Design_and_Assembly_Guidelines_SEN5x.pdf)；[Design Guide](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)
- 固定偏移是恒定负载下的常规软件修正：Bosch 对“负载和自热近似恒定”的嵌入式设备直接减一个温度偏移，并连带湿度，示例 5 °C。ScioSense 用单点稳态平均差，示例 4 °C，参考传感器放在柔性箔上。SEN5x 用稳态外部参考写入 `0x60B2`。AirGradient 室内机提供 `T_calib = Traw × 比例 + 偏移`，比例取 1 即纯偏移。 — [Bosch 第 2.6 节](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)；[APC1 第 9.3.2 节](https://www.sciosense.com/wp-content/uploads/2024/07/APC1-Datasheet.pdf)；[SEN5x engineering guidelines](https://sensirion.com/media/documents/25AB572C/62B463AA/Sensirion_Engineering_Guidelines_SEN5x.pdf)；[AirGradient calibration](https://www.airgradient.com/documentation/kb/temphum-sensor-calibration)
- 热源会变时，一个偏移不够。SEN6x 最多 5 个槽，明文包含 Wi-Fi 模块开关，并要求记下模式切换时刻；每槽有自己的时间常数，因为热阻使偏移不会在开关瞬间跳变。Bosch 另外准备了多个 heat-source 输入，并提到充电和显示状态。青萍在声称已按亮度、CPU 和充放电补偿之后，仍然规定充电中及充电后 30 分钟内不要把温度当环境温度。 — [SEN6x 第 2.3.3 节](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)；[Bosch 集成说明](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)；[青萍手册](https://smartairfilters.com/wordpress/wp-content/uploads/sites/16/2023/07/User-manual.pdf)
- 独立温湿度传感器是已产品化的做法，不要求换掉气体模块。AirGradient ONE / Open Air Max 用独立 SHT41，不使用颗粒物模块内部的温湿度，室内默认不再套热公式。ScioSense 的参考示例也是柔性箔上的独立温度传感器。盛思锐把柔性 PCB 写成降低热传导的办法。 — [AirGradient blog](https://www.airgradient.com/blog/airgradient-calibration-and-data-processing/)；[APC1 datasheet](https://www.sciosense.com/wp-content/uploads/2024/07/APC1-Datasheet.pdf)；[Design Guide](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)
- 气体加热器和主机发热是两条热路径。SGP4x 热板由测量命令维持，退出测量要用关加热器命令；设计指南仍要求把气体传感器放在设备冷区，因为外壳放气随温度升高。BME680 的温度读数同时含传感器元件自热和 PCB 温度。 — [SGP40 datasheet](https://sensirion.com/media/documents/296373BB/6203C5DF/Sensirion_Gas_Sensors_Datasheet_SGP40.pdf)；[SGP Design-In Guide](https://cdn.soselectronic.com/productdata/36/3b/5a915d37/sgp40-sgp40-d-r4.pdf)；[BME680 datasheet 脚注 15](https://resources.ampheo.com/static/datasheets/bosch-global/bme680.pdf)

### Inferences

- 对本仓库这种 ESP32-S3 与五合一模块已经固定在一起、读数稳定偏高 1–2 °C 的装置：若 Wi-Fi 占空比、屏幕和充电状态变化不大，厂商文档支持在稳态下相对一支不受该板加热的参考温度计取一个负数偏移，并按盛思锐恒定绝对湿度公式重算 RH。偏移应在目标外壳和目标无线电负载下测，而不是在模块单独上电时测。SEN5x 默认补偿的前提就是“放在桌上、没有额外热源”。
- 外接一只远离 ESP32 铜皮的 SHT，或把现有温湿度元件用柔性板移到进风处，对应的是盛思锐和 AirGradient 已经写成产品实践的做法，优先于把偏移加大。
- “只在 Wi-Fi 空闲时采样”没有出现在上述模块应用笔记里。SEN6x 的对应做法是把 Wi-Fi 开关当成一个有时间常数的热源槽，采样照常进行，补偿跟随模式。空闲采样也去不掉气体加热器、稳压器和外壳里已经积下的热。

### Gaps

- 没有检索到乐鑫文档把“在 Wi-Fi 空闲窗口读取外部温湿度”列为空气质量产品的推荐校准方法。ESP32 片内温度传感器测的是管芯，不能当作这只五合一模块的参考。
- 没有本模块在 ESP32-S3 旁的热时间常数。SEN6x 表明偏移随模式切换是渐变的，只做一次上电后的单点校准，会在无线电负载改变后失效；具体要等多久，这些文档没有给到这块板。
