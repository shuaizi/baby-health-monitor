# 环境温度传感器的固件补偿与校准

范围：室内环境 / IoT / HVAC / 室内空气质量产品中的环境温度，不是临床体温计。只记录一手或厂商原文能支持的做法。PDF 公式在文本抽取中下标经常丢失；下面只写出原文能核对的关系，不补造系数。

## 稳定的 +1～+2 °C 偏差，何时用常数偏移就够，何时不够？

### Takeaway
常数（一点）偏移是厂商明确接受的做法，但只适用于最终整机、典型工况、热平衡下测到的稳定温升。测量模式、附近发热、气流、环境温度或 Wi-Fi/屏幕/风扇等状态一变，同一常数会被厂商视为不够，需要斜率、多热源槽或按活动切换的补偿。

### Cited Findings
- Bosch 在 BSEC 集成指南中把板上读数偏高解释为传感器忠实测量了自身所在位置：板上有 MCU、Wi-Fi、显示等热源，所以板温高于室温；绝对含水量近似不变，相对湿度也会偏低。算法不知道整机形态，必须由主机提供补偿信息。最简单的情形是负载近似恒定、自热近似恒定，此时向 `bsec_iot_init()` 传入一个温度偏移，从温度中减去，并据此修正湿度。指南举例减去 5 °C：`bsec_iot_init(BSEC_SAMPLE_RATE_ULP, 5.0f, ...)`。 — [Bosch Sensortec, Integration Guide Bosch Software Environmental Cluster (BSEC), BST-BME680-AN009-45, 2017-11-16](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- 同一文档把 BME680 温度称为工厂修调后的局部测量，仍会被外部热源影响。IAQ 方案的传感器热补偿温度为：`BSEC_INPUT_TEMPERATURE − function(传感器工作模式, 传感器供电电压) − BSEC_INPUT_HEATSOURCE`。`BSEC_INPUT_HEATSOURCE` 的单位是 °C，代表器件自身的自热。超低功耗（ULP）模式下传感器自热可忽略；低功耗（LP）默认按 1.8 V 建模，3.3 V 必须使用 `IoT_LP_3_3V.config`。 — [Bosch Sensortec, BSEC Integration Guide, BST-BME680-AN009-45](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- BME680 数据手册：内部温度取决于 PCB 温度、传感器元件自热和环境温度，通常高于环境温度。绝对精度（典型值）在 25 °C 为 ±0.5 °C，在 0～65 °C 为 ±1.0 °C。表中没有给出最大误差列。 — [Bosch Sensortec, BME680 datasheet, BST-BME680-DS001-09, Rev. 1.9, 2024-02](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme680-ds001.pdf)
- Sensirion SCD4x：温度偏移取决于测量模式、附近元件自热、环境温度和气流，因此应在装入最终设备、按应用要使用的工作模式、达到热平衡后测定。出厂默认偏移是 4 °C，建议范围 0～20 °C。该偏移不改变 CO2 精度。要达到湿度/温度规格，客户设备内的温度偏移必须设对。 — [Sensirion, SCD4x Datasheet D1](https://sensirion.com/media/documents/48C4B7FB/67FE0194/CD_DS_SCD4x_Datasheet_D1.pdf)
- SCD4x 给出的特征偏移（数据手册式 (1)，官方 Python API 写全了符号）为 `Toffset_actual = TSCD4x − TReference + Toffset_previous`。`TSCD4x` 是当前温度输出，`TReference` 是参考温度，`Toffset_previous` 是 `get_temperature_offset` 读回的已有偏移。 — [Sensirion, SCD4x Datasheet D1，3.7.1](https://sensirion.com/media/documents/48C4B7FB/67FE0194/CD_DS_SCD4x_Datasheet_D1.pdf)；[Sensirion python-i2c-scd4x API](https://sensirion.github.io/python-i2c-scd4x/api.html)
- Sensirion SEN6x STAR 引擎：器件耗电变成废热，传感器测到的 `TRAW` 高于环境 `TAMB`。偏移补偿估计这一差值并减去。基本做法是稳态下取最后几分钟平均，偏移取参考温度减传感器温度；自热使读数偏高时该系数为负。指南建议先把过温控制在 5 °C 以内再做补偿。若偏移随环境温度变化，一点常数不够，要用斜率做线性补偿。 — [Sensirion, SEN6x Temperature Acceleration and Compensation Instructions, Version 1.1, 2026-01](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- SEN6x 明确把多工况列为常数偏移不够的情形：低功耗、屏幕开关、Wi-Fi 模块开关、风扇等功耗或散热明显不同时，引擎最多为 5 个热源各设一组偏移、可选斜率和升温/降温时间常数。切换模式时要记下时间戳，并等到新的稳态。 — [Sensirion, SEN6x Temperature Compensation Application Note, 2.3.3](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- TI 对片上/热敏传感器的一点校准只消除器件电压偏移或容差偏移，不处理整机热源。CC112x/CC120x：一点校准约可在校准温度附近达到大约 ±1 °C，或在 −40～+85 °C 大约 ±2 °C；更好的精度必须做两点，以修正芯片之间的温度系数。供电电压变化会影响输出。 — [Texas Instruments, DN403 CC112x/CC120x On-Chip Temperature Sensor, SWRA415D](https://www.ti.com/lit/an/swra415d/swra415d.pdf)
- TI SNAA267A：一点校准只改偏移。在冷端（例如冰点）只改偏移，可能让高温端偏差变大，因此“一点校准是否够用要看传感器特性”。高精度还要改斜率，即两点校准。 — [Texas Instruments, SC Temp Sensors Challenge Precision RTDs and Thermistors in Building Automation, SNAA267A](https://www.ti.com/lit/an/snaa267a/snaa267a.pdf)
- TI TMP6x：线性热敏电阻的误差在温度范围内比较一致，因此可以在任意一个温度做单点偏移，去掉热敏电阻和偏置电路（VCC、基准、ADC LSB、偏置电阻）的容差。剩余误差是各元件的 ppm 温漂。文档标题目标是全温区 ±1 °C 或更好，前提是误差形态接近纯偏移，而不是随负载变化的自热。 — [Texas Instruments, Achieve ±1°C Accuracy or Better Across Temperature With Low-Cost TMP6x Linear Thermistors, SNIA049](https://www.ti.com/lit/an/snia049/snia049.pdf)
- SHT2x：传感器与发热元件同板时，应靠通风、减少中间铜层或在传感器周围铣槽来降低传热。测量占空比过高会自热；要把传感器自身自热保持在 0.1 °C 以下，SHT2x 活动时间不应超过 10%（例如 12 bit 时最多每秒两次测量）。这是限制测量功耗，不是用软件减掉一个 1～2 °C 的板级偏移。 — [Sensirion, SHT20 Datasheet, 2.3](https://sensirion.com/media/documents/CCDE1377/635000A2/Sensirion_Datasheet_Humidity_Sensor_SHT20.pdf)
- SHT1x 同样要求活动时间不超过 10%，使自热低于 0.1 °C（12 bit 时最多每秒一次）。片上加热器可使传感器升高约 5～10 °C，读数是被加热元件的温度而不是环境温度，且不适用于持续加热。 — [Sensirion, SHT1x Datasheet, 4.2 与加热器说明](https://sensirion.com/media/documents/BD45ECB5/61642783/Sensirion_Humidity_Sensors_SHT1x_Datasheet.pdf)

### Inferences
- 对已经工厂校准的数字 T/RH 传感器，稳定的 +1～2 °C 偏高若在同一安装、同一气流、同一射频/CPU 占空比下重复出现，行业常规是整机一点偏移，而不是再怀疑传感器的 ±0.2 °C 级芯片误差。
- 下列任一情况使一点偏移不足：偏移随环境温度变（SEN6x 用斜率；TI 在斜率离散时用两点）；Wi-Fi、显示、充电、风扇改变发热（SEN6x 多槽，BSEC 多个 `HEATSOURCE` 及电流/电压输入）；上电后尚未到稳态（SEN6x 的 τ63）；气流与标定时不同（SCD4x 把气流列为偏移的自变量）。
- Bosch 例子用 5 °C，SCD4x 默认 4 °C、建议到 20 °C。1～2 °C 落在这些厂商视为“用一个常数处理”的幅度之内，但常数必须在最终产品的典型工况下重测，不能沿用开发板或开盖台架的数。

### Gaps
- 没有找到把“稳定 +1～2 °C”单独写成合格阈值的 NIST 或 HVAC 标准条款。厂商用的是“恒定负载 / 热平衡 / 过温小于 5 °C”这类条件，而不是 2 °C 这条线。
- 未找到 Espressif 正式应用笔记，说明外部环境温度传感器的 +1～2 °C 可以用一个常数偏移，或在何种条件下该常数失效。ESP-IDF 只讨论片内传感器。

## 厂商如何描述两点校准、出厂偏移寄存器和用户校准？

### Takeaway
数字环境传感器通常出厂逐只校准并写入 OTP/修调系数，用户不能改这份工厂校准。整机自热用另一套用户偏移：SCD4x 和 SEN6x 有可写偏移寄存器；BSEC 用软件输入；SHT4x 命令表中没有用户温度偏移寄存器。两点校准在 TI 的模拟/片上传感器笔记里用于同时修正偏移和斜率；Sensirion 对整机自热的“第二点”是用来求偏移随环境温度的斜率，不是重做传感器出厂校准。

### Cited Findings
- SHT4x：每只传感器单独测试和校准，序列号唯一。校准用的传递标准按计划校准，其上一级参考通过 ISO/IEC 17025 实验室追溯到 NIST。SHT43 另有按 ISO/IEC 17025:2017 认可的三点温度校准，温度为 −30 °C、5 °C、70 °C，证书可按卷从 Sensirion 下载。 — [Sensirion, Datasheet SHT4x, D1 Version 7.3, June 2026，2.2 与 2.4](https://sensirion.com/media/documents/33FD6951/6A7C10A0/HT_DS_Datasheet_SHT4x_V7.3.pdf)
- SHTC3 数据手册用几乎相同的句子说明逐只校准、OTP 中的不可改序列号，以及参考通过 ISO/IEC 17025 实验室追溯到 NIST。典型精度 ±2 %RH 和 ±0.2 °C。 — [Sensirion, Datasheet SHTC3, Version 4, December 2022](https://sensirion.com/file/datasheet_shtc3)
- 本次抽取的 SHT4x I2C 命令表包含测量命令和 20/110/200 mW 加热命令，没有用户可写的温度偏移寄存器。加热期间规格无效；加热器最大占空比 10%，片上温度不得超过 125 °C。加热器不是环境温度校准手段。 — [Sensirion, Datasheet SHT4x V7.3，表 8、表 9 与加热器注意事项](https://sensirion.com/media/documents/33FD6951/6A7C10A0/HT_DS_Datasheet_SHT4x_V7.3.pdf)
- SCD4x `set_temperature_offset` 命令字 `0x241d`，偏移编码为 `Toffset[°C] × 65535 / 175`（16 bit）。示例：5.4 °C 写成 `0x07E6`。`get_temperature_offset` 为 `0x2318`。设置只在空闲模式可用。默认写在易失存储器；要掉电保持必须发 `persist_settings`。EEPROM 至少承受 2000 次写，因此不应无谓持久化。 — [Sensirion, SCD4x Datasheet D1，3.7.1、3.7.2、3.10.1](https://sensirion.com/media/documents/48C4B7FB/67FE0194/CD_DS_SCD4x_Datasheet_D1.pdf)
- SEN6x 命令 `0x60B2`：偏移为 int16，`T[°C] = value / 200`；斜率为 int16，系数 `value / 10000`；时间常数为秒，经过该秒数后新偏移和斜率施加到 63%，0 表示在下一个约 1 s 测量间隔内立即生效；槽号 0～4。模块已有逐只校准的内部自热动态补偿，这条命令是在其上相加，不是覆盖。参数在易失存储器中，掉电丢失。槽 0 通常用于基础自热，其余槽用于可独立开关的屏幕、Wi-Fi 模块等。 — [Sensirion, SEN6x Temperature Compensation Application Note，3.2 与表](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- SEN5x 应用笔记把默认补偿定义为：传感器放在木桌上，与其他热源/热沉保持距离，且没有明显气流。此条件下温湿度落在规格内。整机一点偏移的做法是：参考温度计放在设备旁但不要近到测到设备散热，两者稳态后求差，按数据手册倍率写入温度偏移。在另一温度、相似通风下重复，可算出斜率。时间常数用于补偿模块启动升温。相对湿度由补偿后的温度自动调整，不要单独补偿。 — [Sensirion, Temperature Acceleration and Compensation Instructions for SEN5x](https://sensirion.com/media/documents/9B9DE2A7/61E957EB/Sensirion_Temperature_Acceleration_and_Compensation_Instructions_SEN.pdf)
- BME680 数据手册给出的 `temp_comp` 计算（`par_t1/t2/t3` 与 `t_fine`）是把原始 ADC 修成局部摄氏温度，属于传感器 API 的工厂系数补偿。数据手册同时说，计算设备外部的环境温度是 BSEC 的功能，不是这条公式。 — [Bosch Sensortec, BME680 datasheet BST-BME680-DS001](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme680-ds001.pdf)
- BSEC 集成指南：恒定自热用 `bsec_iot_init` 的第二个参数；非恒定热源还可提供供电电压、充电状态、显示状态，以及 `BSEC_INPUT_HEATSOURCE` 至 `_8`、辅助温度、电池/USB 电流（mA）和电池电压（mV）。这些是主机输入，不是传感器里的出厂偏移寄存器。 — [Bosch Sensortec, BSEC Integration Guide BST-BME680-AN009-45，1.2.2、1.3.3、4.1.3.2](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- ADI ADT7320/ADT7420 FAQ：不需要用户校准。器件已预校准，测量和数字化的误差都包含在精度规格里。精度做到 0.2 °C（最大，含全部误差）。可追溯到 NIST 等国家标准。FAQ 还写“无需自热或引线电阻方面的顾虑”。热响应取决于安装热质量，大 PCB 会当散热器并拖慢响应；ADI 在柔性 PCB 上做到含信号处理在内小于 2 s。 — [Analog Devices, ADT7320/ADT7420 FAQs](https://www.analog.com/media/en/technical-documentation/frequently-asked-questions/ADT7320_ADT7420_FAQs.pdf)
- ADI 产品简介对同类高精度数字温度传感器写：无需校准，无需自热或线性修正。 — [Analog Devices, World’s Highest Performance Digital Temperature Sensors（产品简介）](https://www.analog.com/media/en/news-marketing-collateral/product-highlight/TemperatureSensors.pdf)
- TI DN102（SoC 温度传感器）：要使计算温度误差落在 ±2 °C 以内，必须做一点校准，因为 ADC 输出可能相对典型曲线有偏移。最简单是在室温 25 °C 测一次输出电压。 — [Texas Instruments, DN102 SoC Temperature Sensor, SWRA101A](https://www.ti.com/lit/an/swra101a/swra101a.pdf)
- TI DN403 两点法：选相差大于 10 °C 的 T0、T1，VDD 设成最终产品电压，测 GPIO1 电压 V0、V1，由此得到该芯片的实际温度系数，而不是使用典型值。文档举例：3 V、典型系数 2.673 mV/°C，只在 25 °C 做一点并沿用典型系数时，某次读数误差为 1.24 °C。 — [Texas Instruments, SWRA415D](https://www.ti.com/lit/an/swra415d/swra415d.pdf)
- TI SNIA049 的用户一点法：用高精度参考（例：TMP117，−20～50 °C 最大误差 ±0.1 °C）比较。偏移 = 滤波后的 TMP6x 温度 − 参考温度，存下来加到以后的读数。建议至少 5000 次 ADC 采样、IIR α = 0.001，以压低噪声。 — [Texas Instruments, SNIA049](https://www.ti.com/lit/an/snia049/snia049.pdf)
- 低成本空气质量传感器的文献做法不是单点：对 AM2315 在约 0～50 °C 用玻璃温度计做校准曲线。工厂校准预期接近斜率 1、截距 0；截距明显偏离 0 说明出厂校准仍需现场改进。升降温太快会使传感器滞后，线性回归失真；稳定平台上的斜率接近 1。这不是 NIST 规程，而是一篇开放获取论文。 — [Atmosphere 2023, 14(2):191](https://www.mdpi.com/2073-4433/14/2/191)

### Inferences
- “出厂偏移”和“用户偏移”在这些文档里是两层：OTP/修调系数保证芯片在规定条件下的局部温度；I2C 偏移或 BSEC 热源输入补偿整机热设计。用用户偏移去“重新校准”一只 SHT/BME 的芯片误差，不是这些数据手册描述的用途。
- 两点程序有两种不同含义，不能混用。TI SWRA415D/SNAA267A 的两点修正传感器增益。SEN5x/SEN6x 的第二点修正自热偏移随环境温度的变化，传感器本身仍用出厂校准。
- SHT 系列若读数稳定偏高 1～2 °C，固件补偿只能在主机侧做，因为抽取到的 SHT4x 命令集没有温度偏移寄存器。SCD4x/SEN6x 则可以把同一常数写进传感器。

### Gaps
- 未打开 Sensirion 文档《Specification Statement and testing humidity sensors》。SHT4x 把典型/最大精度的定义指向该文，本次没有其原文中的统计定义（例如覆盖多少比例的器件）。
- 未找到 HVAC 恒温器厂商（而不是传感器厂商）关于用户温度校准菜单的一手安装手册。传感器厂商材料没有“终端用户随时加减 1～2 °C”的建议；他们要求在设计定型、典型工况下设定。
- BSEC 集成指南本次取自第三方转载的 PDF。文内文档号是 BST-BME680-AN009-45、日期 2017-11-16、版权 Bosch Sensortec。未再从 bosch-sensortec.com 核对是否有更新版把偏移接口改掉。

## 有没有按射频/CPU 活动、供电电压或开机时间成比例扣除发热的公开模型？

### Takeaway
有公开的“按热源状态和供电条件补偿”的方法，但没有公开的、可自行编码的“温度减去 k×Wi-Fi 发射功率或 k×CPU 占用率”公式。Bosch 把与模式和电压有关的自热放在不公开的 `function(...)` 和配置文件里。Sensirion 公开的是每个工况一个偏移加一阶时间常数，而不是与瞬时射频功率成正比的项。

### Cited Findings
- BSEC 把传感器加热器自热写成工作模式和供电电压的函数，并从原始温度中减去；器件自热再减去主机给出的 `BSEC_INPUT_HEATSOURCE`（°C）。函数本体没有展开。ULP 自热可忽略；LP 在 3.3 V 必须加载对应配置，否则补偿不按该电压的自热来。 — [Bosch Sensortec, BSEC Integration Guide BST-BME680-AN009-45](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- 同一接口里，非恒定热源（文档举例为智能手机）需要：辅助温度（最多列出 5 路）、电池电流、USB 电流、电池供电电压（mV）、充电状态（放电 0 / 充电 1 / 充满 2），以及最多 8 个通用热源输入。`BSEC_OUTPUT_AMBIENT_TEMPERATURE` 的说明是：包含传感器加热器发热和器件热源的补偿，并在环境温度变化时做动态补偿。文档没有给出该动态项的方程。 — [Bosch Sensortec, BSEC Integration Guide，`bsec_physical_sensor_t` 与 `BSEC_OUTPUT_AMBIENT_TEMPERATURE`](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- BSEC 配置项单独列出供电电压 1.8 V 或 3.3 V，因为供电电压影响传感器自热。 — [Bosch Sensortec, BSEC Integration Guide，1.2.2](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- SEN6x 多模式补偿把 Wi-Fi 模块开/关列为一个独立热源槽，而不是连续的发射功率。每个槽是一次实验测出的偏移、可选斜率，以及升温/降温时间常数。开机时用 I2C 激活对应槽，该槽叠加到已经激活的槽上。 — [Sensirion, SEN6x Temperature Compensation Application Note，2.3.3 与命令 0x60B2 的槽说明](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- 开机过程：SEN6x 用 τ63。文档要求先算 63% 自热所对应的温度水平，再量从启动到加速后的模块温度曲线穿过该水平的时间，该时间（秒）即时间常数。另一做法是对数据做最小二乘指数拟合，取出时间常数。文本抽取丢失了公式下标，因此这里只采用正文中的“63%”和“指数拟合”表述，不转写残缺公式。基本识别时斜率保持 0，只写偏移和 τ63。 — [Sensirion, SEN6x Temperature Compensation Application Note，2.2 与 2.3.2](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- 热启动：若已知是热启动，可用一个 τ63 = 0 的槽立刻抵消初始过冲，再用同一槽把偏移设为 0、并选择与观测衰减一致的 τ63，使该补偿逐渐退出。这是按开机状态切换的动态偏移，不是 CPU 负载的比例模型。 — [Sensirion, SEN6x Temperature Compensation Application Note，热启动段落](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- 实验条件绑定了“开机后的时间”：上电前所有电子装置包括 SEN6x 和 SensorBridge 都要关掉，适应至少 3 小时；t0 时原始温度与 SHT4x 参考相差不得超过 0.5 °C，否则适应不够。启动记录若有延迟会引入启动误差。稳态可能要数小时。 — [Sensirion, SEN6x Temperature Compensation Application Note，2.2.1 与 2.3.1](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- ADT75 数据手册给出的是传感器自身功耗造成的自热，不是射频模型：`ΔT = PDISS × θJA`。25 °C、3.3 V、静态耗散典型 798.6 µW、8 引脚 MSOP 在自由空气中 θJA = 205.9 °C/W，自热约 0.16 °C。掉电且 1 SPS 时静态耗散典型 78.6 µW，自热约 0.016 °C。误差大小还取决于封装导热、安装方式和气流。电流耗散被说成与温度误差成比例，所以应尽量减小电流。 — [Analog Devices, ADT75 datasheet，Self-Heating Effects；本次文本来自该数据手册的转载件](https://datasheet.octopart.com/ADT75ARMZ-REEL7-Analog-Devices-datasheet-21363207.pdf)
- ESP32-S3 片内温度传感器被乐鑫写成测量硅片内部温度：能反映温度变化，但不能给出精确绝对值，不建议用于环境温度。驱动里的 DAC 用于片内测量补偿，文档没有把它描述成按 Wi-Fi 发射或 CPU 负载扣减环境温度的模型。 — [Espressif, ESP-IDF Programming Guide, Temperature Sensor (ESP32-S3)](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/temp_sensor.html)
- 乐鑫员工在 ESP32 论坛写道：片内温度传感器芯片间随机偏移很大，适合看温度变化，不能由此推断绝对温度；ADC 的 Vref/两点校准是另一子系统，不会提高该温度传感器精度。论坛用户报告打开 Wi-Fi 后片内读数上升，并用温度计看到近似线性，从而自己做修正。这是用户观察，不是乐鑫发布的补偿公式。 — [ESP32 Forum, “About temprature_sens_read();”](https://esp32.com/viewtopic.php?t=4632)
- SHT 数据手册中的“温度补偿”是湿度信号补偿（SHT1x：约 0.12 %RH/°C @ 50 %RH，系数在表 7），不是从温度读数中扣除板级发热。 — [Sensirion, SHT1x Datasheet](https://sensirion.com/media/documents/BD45ECB5/61642783/Sensirion_Humidity_Sensors_SHT1x_Datasheet.pdf)

### Inferences
- 可引用的活动相关方法是状态离散的：模式/电压配置（BSEC）、热源开/关槽（SEN6x）、电流与充电状态输入（BSEC，方程不公开）、以及从上电到 63% 温升的时间常数（SEN6x）。它们都要求先在该状态下实测偏移。
- ADT75 的 `P × θJA` 能解释零点几摄氏度的传感器自热，量级小于题目中的 1～2 °C。1～2 °C 更符合 BSEC/Sensirion 所写的整机废热，而不是传感器测量电流本身。
- 未见到把 CPU 占用率或 Wi-Fi TX 占空比当作连续自变量、并给出系数的厂商公式。把发射功率线性外推到温度，会超出已发表模型。

### Gaps
- `function(sensor operation mode, sensor supply voltage)` 的具体系数不在集成指南中。配置文件是二进制，本次没有逆向。
- 没有找到 Espressif 硬件设计指南中关于外部 SHT/BME 的软件热补偿模型。检索到的 MeshKit 文档只说明板上有 HTS221 的 3.3 V 和 I2C，没有热补偿算法。
- 没有找到“开机后第 N 分钟减去某摄氏度”的通用表。SEN6x 的 τ63 必须按该整机实验提取。

## 参考条件（静止空气与流动空气、传感器位置）如何影响 1～2 °C 的修正？

### Takeaway
这 1～2 °C 是安装点和气流下的热偏移，不是空气温度的本征误差。厂商要求参考探头测环境空气、不要贴着被测设备或 PCB；静止、无强制对流是 SEN 系列标定补偿的默认条件。通风既会减小传热误差，也会改变已经写死的偏移，所以换气后必须重测偏移。

### Cited Findings
- SCD4x：温度偏移可以随测量模式、附近元件自热、环境温度和气流改变，所以要在最终设备的典型工作条件（含将使用的测量模式）和热平衡下确定。 — [Sensirion, SCD4x Datasheet D1，3.7.1](https://sensirion.com/media/documents/48C4B7FB/67FE0194/CD_DS_SCD4x_Datasheet_D1.pdf)
- SEN6x 实验环境：两个气候箱或房间，无强制对流，温度稳定；两点之间大约差 10 °C。波动和漂移会降低补偿质量。环境中不要有正在运行的空调。设备必须按最终使用方向放置，并按最终应用运行；灯、屏幕亮度或任一元件开关都会改变功耗和废热。小型设备应放在与实际类似的表面上，室内空气质量监视器的例子是木板，用来模拟桌子或边柜。参考用的第二只 SEN6x 至少离开设备 10 cm，出风口背向设备。 — [Sensirion, SEN6x Temperature Compensation Application Note，2.1](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- SEN5x 默认补偿的参考条件是木桌、远离其他热源、避免明显气流，以免对流额外带走热量。参考探头不要离传感器太近，以免热传递。气流或安装一变，就要重做偏移；第二点必须保持相似的通风。 — [Sensirion, SEN5x Temperature Acceleration and Compensation Instructions](https://sensirion.com/media/documents/9B9DE2A7/61E957EB/Sensirion_Temperature_Acceleration_and_Compensation_Instructions_SEN.pdf)
- SHT4x：湿度响应时间 τ63% = 4 s 是在 25 °C、1 m/s 气流下测的；应用中的响应时间取决于设计导入。温度响应时间标称 τ63% = 2 s，脚注写明取决于传感器基板导热和应用中的设计导入。规格没有给出“1 m/s 气流会把 2 °C 热偏移变成多少”的数。 — [Sensirion, Datasheet SHT4x V7.3，表 1 脚注 9、表 2 脚注 12](https://sensirion.com/media/documents/33FD6951/6A7C10A0/HT_DS_Datasheet_SHT4x_V7.3.pdf)
- SHT2x：若与发热元件同板，降低传热的措施包括通风、减少传感器与其余 PCB 之间的铜层，或在传感器周围铣槽。比较湿度时，参考传感器与被测传感器温度必须相同。 — [Sensirion, SHT20 Datasheet，2.3](https://sensirion.com/media/documents/CCDE1377/635000A2/Sensirion_Datasheet_Humidity_Sensor_SHT20.pdf)
- TI SNOA967A：用 SMT 器件测环境空气很困难，因为系统内其他元件会传热。局部温度传感器测的是自己的晶片温度。主要热路径是裸露焊盘（若有），其次是引脚，模塑料较慢。SMT 传感器容易测到 PCB 温度而不是空气温度；测空气就必须在布局上隔离。空气导热系数 0.0275 W/(m·K)，铜为 385。文档给出的是铺铜、隔离岛、开孔、边缘连接器等硬件措施，没有给出一个可随风速改写的 1～2 °C 软件项。 — [Texas Instruments, Temperature sensors: PCB guidelines for surface mount devices, SNOA967A, 2017-07，修订 2019-01](https://www.ti.com/lit/an/snoa967a/snoa967a.pdf)
- ADT75：自热误差取决于封装导热、安装方式和气流。自由空气中的算例是 0.16 °C（3.3 V 静态）和 0.016 °C（掉电、1 SPS），不是 1～2 °C，也没有给出风速曲线。 — [Analog Devices, ADT75 datasheet，Self-Heating Effects](https://datasheet.octopart.com/ADT75ARMZ-REEL7-Analog-Devices-datasheet-21363207.pdf)
- BME680 数据手册脚注：内部温度传感器的值取决于 PCB 温度、元件自热和环境温度，通常高于环境温度。因此同一颗传感器移到板上另一位置，规格中的 ±0.5 °C 典型精度并不自动变成环境空气精度。 — [Bosch Sensortec, BME680 datasheet，表 8 脚注 15](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme680-ds001.pdf)
- SCD4x 温度响应时间 τ63% 典型 120 s（周期测量模式），脚注写明响应时间取决于设计导入、信号更新率和最终应用环境。 — [Sensirion, SCD4x Datasheet D1，表 3 与脚注 7](https://sensirion.com/media/documents/48C4B7FB/67FE0194/CD_DS_SCD4x_Datasheet_D1.pdf)

### Inferences
- 在静止空气、传感器靠近 SoC 或稳压器时测到的 +1～2 °C，不能直接用于有风扇、风道或开孔外壳的产品。SEN5x 把“明显气流”写成会额外散热的因素，补偿实验还明确要求无强制对流。
- 参考温度计若贴在 PCB、外壳或设备出风处，会把热偏移的一部分收进“参考值”，从而把该减去的 1～2 °C 测小。Sensirion 要求参考远离设备散热，SEN6x 给出至少 10 cm 的例子。
- 布局隔离（铣槽、减少铜、隔离岛）是 TI 和 Sensirion 对这几摄氏度偏差的第一手段。软件偏移是隔离之后仍剩下的稳态差，而且只在标定气流下有效。

### Gaps
- 一手文档没有给出“静止空气改为 1 m/s 后，1～2 °C 偏移会缩小多少摄氏度”的测量表。SHT4x 的 1 m/s 只用于湿度响应时间，不能换成热偏移系数。
- 没有找到针对室内 IAQ 外壳、比较开孔/封闭/风扇三态的厂商量化实验，除了 SEN6x 要求用户自己对风扇等模式各测一个槽。

## 做完简单偏移后，应按数据手册的典型误差还是最大误差来声称精度？

### Takeaway
简单偏移去掉的是整机稳态温升，不去掉传感器规格里的允许误差。偏移设对之后，能声称的是该产品在数据手册条件（往往还要加上“偏移已按整机设好”）下的典型值；最大误差通常更大，且常只画在图上。不能把参考温度计的不确定度或“校准后误差为零”写成产品精度。

### Cited Findings
- SCD4x 写明：设计导入、自热、工作模式和环境会影响温湿度性能；要达到表 2、表 3，客户设备内的温度偏移必须设正确。温度精度（典型）在 15～35 °C 为 ±0.8 °C，在 −10～60 °C 为 ±1.5 °C。重复性 ±0.1 °C，漂移 <0.03 °C/年。表中精度列是典型值，没有并列的最大误差。测量范围 −10～60 °C。 — [Sensirion, SCD4x Datasheet D1，1.2 与表 3](https://sensirion.com/media/documents/48C4B7FB/67FE0194/CD_DS_SCD4x_Datasheet_D1.pdf)
- SHT4x 温度精度：SHT40 与 SHT41 典型 ±0.2 °C，最大见 Figure 10/11；SHT45 典型 ±0.1 °C，最大见 Figure 13；SHT43 只给最大曲线（Figure 12）。重复性（3σ）高/中/低为 0.04/0.07/0.1 °C。分辨率 0.01 °C。长期漂移典型 <0.03 °C/年（SHT43 典型 <0.01 °C/年）；脚注写最大 <0.04 °C/年，且 SHT43 不同。典型与最大的定义指向《Specification Statement and testing humidity sensors》，本数据手册没有把最大误差写成一个单一的 ±x °C。图的文字抽取能看到 ±1.0 到 ±0.2 的刻度，但不能可靠读出某一温度点的最大误差，故不引用具体最大读数。 — [Sensirion, Datasheet SHT4x V7.3，表 2 与 Figure 10–13](https://sensirion.com/media/documents/33FD6951/6A7C10A0/HT_DS_Datasheet_SHT4x_V7.3.pdf)
- SHT3x：SHT35 温度精度典型 ±0.1 °C（20～60 °C），SHT30 典型 ±0.2 °C（0～65 °C），SHT31 典型 ±0.2 °C（0～90 °C）；最大均指向图，不是一个数字。 — [Sensirion, Datasheet SHT3x-DIS](https://sensirion.com/media/documents/213E6A3B/63A5A569/Datasheet_SHT3x_DIS.pdf)
- SHT20：温度精度典型 ±0.3 °C，最大见 Figure 3。 — [Sensirion, SHT20 Datasheet](https://sensirion.com/media/documents/CCDE1377/635000A2/Sensirion_Datasheet_Humidity_Sensor_SHT20.pdf)
- SHTC3：典型 ±0.2 °C；最大见湿度/温度规格图。工厂校准追溯 NIST，但这是芯片校准，不包含用户 PCB 的热偏移。 — [Sensirion, Datasheet SHTC3](https://sensirion.com/file/datasheet_shtc3)
- BME680：25 °C 绝对精度典型 ±0.5 °C，0～65 °C 典型 ±1.0 °C，输出分辨率 0.01 °C，最低过采样 RMS 噪声典型 0.005 °C。同一脚注说明该值通常仍高于环境温度。表内没有最大列。因此“减去一个常数之后精度就是 ±0.5 °C”并不被数据手册直接保证，除非这个常数正好等于当时的板温抬升，且工作条件与规格条件一致。 — [Bosch Sensortec, BME680 datasheet，表 8](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme680-ds001.pdf)
- ADI 把“不再做用户校准”和“规格已含误差”绑在一起：ADT7320/ADT7420 FAQ 写最大 0.2 °C（含全部误差），并声明无需用户校准、无需为自热再做修正。这与 SHT/BME 不同：后者的典型精度是局部传感器精度，整机热偏移要另补。 — [Analog Devices, ADT7320/ADT7420 FAQs](https://www.analog.com/media/en/technical-documentation/frequently-asked-questions/ADT7320_ADT7420_FAQs.pdf)
- 若自热没有被工况覆盖，ADI 自己的 ADT75 仍要求把 `P × θJA` 算进误差。自由空气、3.3 V 静态约 0.16 °C，且随气流变化。一点软件偏移若不随功耗更新，就不能把数据手册的 ±1 °C 级精度原样当成环境空气精度。 — [Analog Devices, ADT75 datasheet，Self-Heating Effects](https://datasheet.octopart.com/ADT75ARMZ-REEL7-Analog-Devices-datasheet-21363207.pdf)
- 一点校准之后 TI 仍然保留剩余误差，而不是声称等于参考温度计：CC112x 一点校准后约 ±1 °C（校准点附近有限范围）或约 ±2 °C（−40～85 °C）；DN102 说一点校准是为了把误差保持在 ±2 °C 以内；TMP6x 文档的目标是全温区 ±1 °C 或更好，但剩余的是 ppm 温漂，且偏移测量本身要用强滤波。 — [Texas Instruments, SWRA415D](https://www.ti.com/lit/an/swra415d/swra415d.pdf)；[SWRA101A](https://www.ti.com/lit/an/swra101a/swra101a.pdf)；[SNIA049](https://www.ti.com/lit/an/snia049/snia049.pdf)
- SEN6x 建议过温先小于 5 °C 再补偿，并用 SHT4x 作参考。文档描述补偿后信号可以与参考对齐，并允许微调偏移和 τ63。它没有写“补偿后产品精度等于 SHT4x 的 ±0.1 °C”。参考放置、无空调、无强制对流和模式一致是对齐的前提。 — [Sensirion, SEN6x Temperature Compensation Application Note](https://sensirion.com/media/documents/C964FCC8/69709EC3/PS_AN_SEN6x_Temperature_Compensation_and_Acceleration_Application_No.pdf)
- SHT4x 最佳性能区是 5～60 °C、20～80 %RH。长期漂移典型 <0.03 °C/年。即便偏移在某一天对掉了 1～2 °C，规格仍随时间和温区变化。 — [Sensirion, Datasheet SHT4x V7.3，2.2 与 2.3](https://sensirion.com/media/documents/33FD6951/6A7C10A0/HT_DS_Datasheet_SHT4x_V7.3.pdf)

### Inferences
- 对 SHT40/41 一类器件，芯片典型误差约 ±0.2 °C，最大误差在温区两端明显更大（图上刻度到 ±1 °C 量级，但不应把刻度当成读数）。稳定的 +1～2 °C 偏高大于典型芯片误差，符合“整机热偏移”而不是“传感器超差”。减去该偏移后，在标定那一个工况下，剩余不确定度仍至少包括：典型或最大芯片误差、重复性、参考温度计不确定度，以及漂移（典型 <0.03 °C/年这一量级）。
- SCD4x 是少数把“偏移设对”写成规格前提的器件：设对之后，室内常用 15～35 °C 的温度规格仍是典型 ±0.8 °C，不是 ±0.1 °C。
- BME680 数据手册只给典型 ±0.5 / ±1.0 °C，且承认读数通常高于环境。对外声称应使用“典型”，并说明是补偿了整机偏移之后的局部规格，不能写成最大误差 ±0.5 °C，因为表中没有这个最大列。
- ADT7420 这类“无用户校准、最大 0.2 °C”的器件，若整机仍然偏高 1～2 °C，FAQ 的 0.2 °C 不能再直接作为环境空气指标；偏高来自安装热路径，规格没有把 PCB 废热包含进去。

### Gaps
- 没有把 SHT 精度图上的最大误差逐点数字化。最大误差只能说“见数据手册图”，不能在本笔记中写成某个 ±x.xx °C。
- 未取得《Specification Statement and testing humidity sensors》，因此不能说明 Sensirion 的“最大”是出厂 100% 筛选限、还是统计包容区间。
- 没有厂商声明：完成用户一点偏移后，可以把产品精度写成优于数据手册典型值。SEN6x 只说可以与该次实验的参考对齐。
