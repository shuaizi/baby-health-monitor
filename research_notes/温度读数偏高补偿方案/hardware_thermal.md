# 板载温度传感器读数偏高：厂商硬件与热设计惯例

范围：环境 / HVAC / 室内空气质量用板载传感器（Sensirion SHT 与 SEN5x、Bosch BME280/BME680、TI TMP116/TMP117、ADI/ST 温度传感器布局笔记、ESP32 片内传感器）。不包含医用体温计的探头结构。只记录厂商原文中的数字；未给出度数的地方明确写出。

文档年代（引用时已标明）：

- 现行：Sensirion《Design Guide for Humidity and Temperature Sensors》，文内 Version 2、March 2024，版权 2024；BME680 数据手册 BST-BME680-DS001 Rev 1.9，2024-02；TMP117 数据手册 Rev. D（ti.com 现行页）；ESP-IDF 稳定版 ESP32-S3 温度传感器说明。
- 仍在官网、但早于 2024：TI SNOA967A（2017-07，修订 2019-01）、SNOA966B（2017-08，修订 2018-09）、SNOAA01（2018-07）、SNOA986A；Bosch BST-BME280-HS006-00（2018-05）；ST AN5449 Rev 1（2020-04）；Sensirion SEN5x 机械指南 Version 1.0（2021-06）。
- 更早、且应单独看待：Bosch BSEC 集成指南 BST-BME680-AN009-45，页眉日期 2017-11-16。本次文本取自第三方镜像，检索时未稳定落到 bosch-sensortec.com 的同名现行下载，内容以该 PDF 页眉为准。Analog Devices AN-892 Rev. 0 仍挂在 analog.com，页面未给出版年份，布局原则早于上述 2017–2024 笔记，且没有误差度数。

## 为什么板载温度传感器常常比真实环境空气高 1–2 °C？

### Takeaway

厂商把偏高拆成两条大小差一个数量级的路径：低功耗数字传感器芯片自己的自热，在常规占空比下是几十毫摄氏度；1 °C 以上的偏高，原文归因于同一块板上的 MCU、无线、显示、充电/电源，经 PCB 铜皮和 FR4 传导，再加上外壳里被加热的空气。Bosch 写明片内温度“通常高于环境温度”，但现行数据手册没有把这个“通常”量化成 1–2 °C。

### Cited Findings

- Sensirion 2024 设计指南：外部热源靠近传感器会使温度读数升高、相对湿度下降。在 90 %RH 时，1 °C 的温度偏差对应约 5 %RH 的湿度偏差。热传导（电源、微处理器、显示屏经 PCB）被写成“更严重、也最常见”的温度偏差来源；对流和辐射是第二条路径，传感器不应处在其他元件加热过的气流里。器件级自热随充电、高功耗模式（文中举例为最高屏幕亮度）增大。即便“无瑕”的热设计仍可能留下残余偏移，需用算法补偿，并且温度补偿后必须同时补偿 RH。该指南的自热对比图是示意图，没有标出度数。数字传感器被推荐为默认选择；元件级自热“对模拟传感器可以很显著”。 — [Sensirion Humidity and Temperature Design Guide, Version 2, March 2024](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)
- Sensirion 支持 FAQ（现行页面，未标年份）：温度相对参考仪器偏差的可能原因包括附近加热或制冷元件、连续测量过于频繁（自热）、外壳拖慢响应、用导线连接传感器、VDD 与 GND 之间缺少去耦电容。 — [Sensirion FAQ, Temperature deviation to a reference device](https://sensirion.com/products/support/faq)
- SHT4x 数据手册 V7.3：标题平均电流 0.4 µA，空闲 80 nA；测量电流典型 320 µA、最大 500 µA；1 次/秒、中等重复性时平均电流典型 1.2 µA。温度精度典型最高到 ±0.1 °C 或 ±0.2 °C（视型号）。数据手册没有给出“正常测量模式下自热多少 °C”。片内加热器是另一功能：典型 20 / 110 / 200 mW，加热期间规格无效，最高约 75 mA。中心焊盘不建议焊接，原文理由是它会当散热器，使加热器达不到规格，不是环境温度误差的量化说明。 — [Datasheet SHT4x V7.3](https://sensirion.com/media/documents/33FD6951/6A7C10A0/HT_DS_Datasheet_SHT4x_V7.3.pdf)
- SHT3x-DIS 数据手册：ALERT 脚灌电流可能引起自热，只用来驱动晶体管则可避免；周期采样表注记“在最高 mps 设定下传感器可能自热”。最高档为 10 次/秒。原文没有给出该自热的度数。1 次/秒、最低重复性、单次模式的平均电流典型 1.7 µA；测量时典型 600 µA。加热器功率 3.6–33 mW，视供电而定。 — [Datasheet SHT3x-DIS](https://sensirion.com/media/documents/213E6A3B/63A5A569/Datasheet_SHT3x_DIS.pdf)
- BME680 数据手册 Rev 1.9（2024-02），温度规格脚注：片内温度传感器的读数取决于 PCB 温度、传感元件自热和环境温度，并且“通常高于环境温度”。25 °C 绝对精度典型 ±0.5 °C，0–65 °C 典型 ±1.0 °C；这些精度是片内温度本身，不是相对房间空气的误差。仅测温度、1 Hz forced mode 的供电电流典型 1.0 µA。数据手册没有写“通常高多少度”。 — [BST-BME680-DS001 Rev 1.9](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme680-ds001.pdf)
- BME280 数据手册（官网 BST-BME280-DS002）：同样的脚注——读数取决于 PCB 温度、元件自热和环境温度，通常高于环境温度。25 °C 绝对精度典型 ±0.5 °C；仅温度、1 Hz forced mode 电流典型 1.0 µA。同样没有量化“高于环境”的度数。 — [BST-BME280-DS002](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme280-ds002.pdf)
- Bosch BSEC 集成指南 BST-BME680-AN009-45（2017-11-16，见文首年代说明）：示例板上温度“三十多度”、对照参考温度计后“确实高了几度”（a few degrees too high）。原文把原因写成板上热源（举例 MCU、Wi-Fi 芯片、显示屏），传感器准确测的是它所在位置的温度，而不是房间环境。绝对含水量近似不变，所以板上相对湿度会偏低。气体传感器加热器的自热另算：BSEC 输出先按工作模式和供电电压扣除传感器加热，再减去用户提供的 `BSEC_INPUT_HEATSOURCE`（器件自身热）。文中写明 ULP 模式的传感器自热可忽略；LP 模式默认按 1.8 V 补偿，3.3 V 需使用 `IoT_LP_3_3V.config`。没有给出加热器自热的度数。 — [BST-BME680-AN009-45（2017，本次为第三方镜像 PDF）](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- SEN5x 数据手册（Version 2，March 2022）：温度/湿度输出默认已补偿模块自身自热（风扇和激光）。典型温度精度 ±0.45 °C、最大 ±0.7 °C（15–30 °C、50 %RH），该精度对应补偿后的输出。装进整机后，其他元件会改变热耦合，补偿参数可能要改。机械指南把额外热源点名为微控制器、电池、Wi-Fi 模块、显示屏，并写“过大的温度偏移”会使性能变差，但没有定义“过大”是多少度。 — [Datasheet SEN5x](https://sensirion.com/media/documents/6791EFA0/62A1F68F/Sensirion_Datasheet_Environmental_Node_SEN5x.pdf)；[Mechanical Design and Assembly Guidelines for SEN5x, v1.0, June 2021](https://sensirion.com/media/documents/546FBC5B/61E9586E/Sensirion_Mechanical_Design_and_Assembly_Guidelines_SEN5x.pdf)
- TMP117 数据手册 Rev. D：连续转换、64 次平均、转换周期时间为 0、3.3 V、25 °C、静止空气、焊在 11 mm × 20 mm × 1.1 mm 试样板上，功耗 410 µW，自热约 40 m°C，到 150 °C 升到约 52 m°C。8 次平均（约 125 ms）加 1 秒转换周期，在多数情况下足够让器件冷回环境并消除该自热。1 Hz 转换周期典型电流 3.5 µA。 — [TMP117 datasheet Rev. D](https://www.ti.com/lit/ds/symlink/tmp117.pdf)
- TI SNOA986A（TMP116/TMP117）：典型条件（3.3 V、8 次平均、1 次/秒）功耗 53 µW（25 °C）；供电更高、采样更密时功耗可接近 1 mW。静止空气热阻 260–320 m°C/mW（21 mm × 11 mm 试样板，各种板厚和朝向）。平均功耗低于 0.1 mW 时，该笔记把自热列为可以忽略的情形之一。引脚把 PCB 热量的大部分传入裸片：ADI 的更早笔记给出 60%–65% 经引脚，GND 脚热阻最低（见下条）。 — [SNOA986A](https://www.ti.com/lit/an/snoa986a/snoa986a.pdf)
- Analog Devices AN-892 Rev. 0（更早，页面无年份）：现代温度传感器电流为 µA 级，“功耗以及随之而来的自热，不是需要过度担心的因素”。同一份笔记：引脚传递 PCB 热量的 60%–65% 到裸片热传感器。没有给出自热或板热的度数。 — [AN-892](https://www.analog.com/en/resources/app-notes/an-892.html)
- TI SNOA967A（修订 2019-01）：贴片温度传感器测的是自己的裸片温度，因而容易测到 PCB 温度而不是空气。主导热路径依次为：有裸露焊盘时焊盘最主导；无焊盘时引脚最显著；塑封料导热低、更慢。热源被点名为 CPU、GPU、FPGA 和稳压器。铜的导热率约为 FR4 的 1500 倍。按该笔记的算例，1 m × 1 m、1.6 mm FR4 的热阻为 2500 °C/W；同样面积的两层 1 oz（35 µm）铜各约 3710 °C/W；与 FR4 并联后截面等效热阻 1494 °C/W。这是导热能力的数量级说明，不是某块产品板上的温度误差。 — [SNOA967A](https://www.ti.com/lit/an/snoa967a/snoa967a.pdf)
- ST AN5449 Rev 1（2020-04）：对文中定义的一块 1 cm 尺度截面，1.6 mm FR4 热阻 2500 °C/W，35 µm 铜 74.21 °C/W，二者并联 72.07 °C/W，铜约低 34 倍。几何与 TI 的 1 m × 1 m 算例不同，两个 °C/W 不能直接对比，结论相同：铜决定板内导热。传感器长时间保持工作会因测量和通信而升温，建议降低占空比。没有给出该自热的度数。 — [AN5449](https://www.st.com/resource/en/application_note/an5449-temperature-sensors-guidelines-for-system-integration-stmicroelectronics.pdf)
- Espressif，ESP-IDF 稳定版 ESP32-S3：片内温度传感器“主要用来测量硅片内部温度”，“不能给出精确测量值”，“不建议用于环境温度测量”。读数“通常与环境温度不同”，因为传感器在芯片内部、测的是芯片温度。文档没有给出与环境空气相差多少度，也没有外部 SHT/BME 的布局说明。ESP32（初代）论坛中，Espressif 回复片内传感器有较大的、逐片不同的随机偏移，适合看温度变化，不能从中得到绝对温度；GitHub 讨论里，问题作者根据自己的观察把 Wi-Fi 和 240 MHz 运行列为功耗升温的主要因素，这不是数据手册规格。温度传感器功能曾因硬件上不够好而从 ESP32 TRM 中移除，后续驱动支持 ESP32-S2 及以后芯片。 — [ESP-IDF Temperature Sensor, ESP32-S3](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/temp_sensor.html)；[ESP32 论坛](https://esp32.com/viewtopic.php?t=4632)；[espressif/esp-idf#732](https://github.com/espressif/esp-idf/issues/732)

### Inferences

- 1–2 °C 这一量级，和厂商公布的传感器芯片自热（TMP117 约 40 m°C；SHT/BME 在 1 Hz 下平均电流约 1 µA 量级）对不上。能对上的，是“PCB 与外壳热源把传感器所在位置抬高”，Bosch 2017 年示例用的是“高了几度”，Sensirion 用 1 °C 说明湿度会跟着偏 5 %RH。因此行业上把 1–2 °C 当作整机热设计问题，而不是传感器精度档（±0.1–±1 °C）能单独解释的问题。
- 无线模组（ESP32）的片内传感器测的是硅片，Wi-Fi 发射时读数上升是预期行为；它不能当作环境空气传感器，也不能用它的读数代表旁边那颗 SHT/BME 会偏多少。

### Gaps

- 没有任何一份上述现行数据手册把“板载环境传感器通常高 1–2 °C”写成规格或典型值。1–2 °C 是本任务的观察区间，不是厂商公布的典型偏移。
- 未找到 Espressif 硬件设计指南对“ESP32 旁边的外部温湿度传感器会高多少度”的量化。Wi-Fi 引起的板温升没有厂商度数。
- BME680 气体加热器在 LP/3.3 V 下贡献多少 °C，集成指南只要求换配置文件，没有度数。
- SHT 数字传感器在 1 Hz 正常测量下的自热度数，设计指南和 SHT4x 数据手册都没有给。只写了最高采样率“可能自热”，以及模拟传感器自热更显著。

## 厂商建议的布局、开槽、隔热、远程探头和外壳开孔

### Takeaway

各家环境测温的硬件建议高度同构：传感器放到器件边缘或进风口、远离 MCU/无线/电源/显示；切断传感器周围的铜皮和 FR4（窄走线、隔离岛、铣槽或穿孔）；外壳用小死区加大开口，并挡住已被加热的空气。柔性板或单独小传感器板是同一原则的加强版。没有一份检索到的厂商笔记把“安装柱/standoff”写成温度补偿手段。

### Cited Findings

- 放置。Sensirion 2024：传感器尽量靠近被测空气，最好在器件角落或至少在边缘；环境气流能加强耦合。热源尽量远，并考虑机内气流方向。不要让传感器暴露在阳光等直接热辐射下，辐射强时应屏蔽整个外壳。 — [Sensirion Design Guide, 2024](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)
- 放置。TI SNOA967A：传感器放在 PCB 角落、远离主发热 IC。SNOAA01（2018-07）的恒温器示意：传感器放在进风口、远离 CPU，系统自热形成的被动气流把外部空气带过传感器。机壳内热量更集中，开敞和封闭两种情况都要远离热源。SNOA966B 结论另有一条：电路板竖直放置，以改善气流并减少积尘。 — [SNOA967A](https://www.ti.com/lit/an/snoa967a/snoa967a.pdf)；[SNOAA01](https://www.ti.com/lit/ab/snoaa01/snoaa01.pdf)；[SNOA966B](https://www.ti.com/lit/an/snoa966b/snoa966b.pdf)
- 距离表（仿真，不是实测产品误差）。热源 40 °C、环境 20 °C 时建议距离 7.62 mm；热源 60 °C 时 15.24 mm；热源 100 °C 时 38.1 mm。SNOA966B 与 SNOAA01 的表一致。SNOA966B 的试验热源是功率电阻，环境箱为静止空气。Bosch 2018 年写“合理距离”取决于客户变量，必须逐案确定，不给毫米数。 — [SNOA966B](https://www.ti.com/lit/an/snoa966b/snoa966b.pdf)；[SNOAA01](https://www.ti.com/lit/ab/snoaa01/snoaa01.pdf)；[BST-BME280-HS006-00, May 2018](https://www.bosch-sensortec.com/media/boschsensortec/downloads/handling_soldering_mounting_instructions/bst-bme280-hs006.pdf)
- 铜皮与开槽。Sensirion 2024 与 FAQ：减薄金属连线、去掉传感器周围不必要的金属、铣槽或蚀刻狭缝；可用窄桥把传感器连到主板。FAQ 还建议降低采样率，并在 VDD/GND 靠近管脚处放典型 100 nF 去耦。 — [Design Guide, 2024](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)；[Sensirion FAQ](https://sensirion.com/products/support/faq)
- 铜皮与开槽。TI：地平面不要从其他 IC 延伸到传感器；传感器两侧做一小块独立铜皮，用过孔把顶底连起来，并在铜皮上开阻焊，使空气耦合更快；主区域用地平面网格进一步减小热流。隔离岛是绕传感器走一圈部分铣槽，利用空气导热远低于 FR4。穿孔是替代方案，TMP116 EVM 即此做法。岛上只放传感器和旁路电容，热质量越小响应越快。走线放在底层，热源在顶层时避免顶层走线。靠近热源时加大气隙；离得远时，更宽的槽不再提供额外屏蔽，但可能仍改善响应时间。SNOA966B 结论还有：不要在传感器下方铺铜；露出的铜用锡膏覆盖以防氧化；为提高精度不要焊接导热焊盘。 — [SNOA967A](https://www.ti.com/lit/an/snoa967a/snoa967a.pdf)；[SNOA966B](https://www.ti.com/lit/an/snoa966b/snoa966b.pdf)
- SNOA966B 试样布局尺寸（供复现，不是误差）：岛约 240 × 260 mil，气隙 40 mil（约 1.02 mm）；最好的 Layout F 为 190 × 170 mil，顶底铜皮等于中心焊盘 64 × 40 mil，阻焊去掉。近距离对比用过 0.508 mm，远距离用过 15.24 mm；槽宽对比过约 0.8 mm 与 1.8 mm，以及 1.52 mm 加到 2.54 mm。 — [SNOA966B](https://www.ti.com/lit/an/snoa966b/snoa966b.pdf)
- 铜皮与开槽。Bosch HS006（2018-05，针对手机内的 BME280，仍是官网现行装联说明）：金属互连尽量薄并与热源（文中举例微控制器）保持距离；传感器周围开槽（trench）；避免厚金属。图示还包括用铣槽或很小的 PCB 连接把传感器与主板热断开。占空比不超过 10% 以避免自热。 — [BST-BME280-HS006-00](https://www.bosch-sensortec.com/media/boschsensortec/downloads/handling_soldering_mounting_instructions/bst-bme280-hs006.pdf)
- 铜皮与开槽。ADI AN-892（更早）：环境测量用网格地、缩小地面积、传感器单独地平面、窄地连接、尽量远离热源；热源下方反而用实心地并打开阻焊，让热源自己散掉。这与“测 PCB/元件温度”的做法相反：测元件时要共地、所有 GND 脚接到热源地、尽量靠近。 — [AN-892](https://www.analog.com/en/resources/app-notes/an-892.html)；[Measuring Ambient Temperature, Analog Dialogue](https://www.analog.com/en/resources/analog-dialogue/articles/measuring-ambient-temperature.html)
- 铜皮与开槽。ST AN5449（2020-04）把方法按常用程度排了序：最常用、最容易的是隔离岛，槽尽量大并放在传感器与热源之间；其次是穿孔分区，通常会加大 PCB，隔热只比开槽略好；若可以，用柔性板，连接器加上更薄的板，热阻高得多；边缘连接器热阻也很高，但连接器在垂直于板的方向占用很大体积。另外建议更薄的 PCB、信号走到底层、降低传感器占空比。 — [AN5449](https://www.st.com/resource/en/application_note/an5449-temperature-sensors-guidelines-for-system-integration-stmicroelectronics.pdf)
- 柔性板与远程小主板。Sensirion：柔性 PCB “显著降低热传导”，图中作为更精细的设计，传感器靠近外壳开口，可加过滤膜。TI：只含温度传感器的小 PCB，用边缘连接器接到主板，是避免主板热量传过来的“高效”方法；连接器应远离主热源，以免辐射热干扰。柔性板还可用来减小热质量；板厚例子是 0.8 mm，而不是标准 1.6 mm FR4。SNOA986A 的试样：0.5 m/s 气流下，1.62 mm 硬板热阻 236 m°C/mW，0.15 mm 柔性板 190 m°C/mW；2 m/s 时分别为 200 与 156 m°C/mW。这是传感器到空气的热阻，不是主板热泄漏的度数。 — [Sensirion Design Guide, 2024](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)；[SNOA967A](https://www.ti.com/lit/an/snoa967a/snoa967a.pdf)；[SNOA986A](https://www.ti.com/lit/an/snoa986a/snoa986a.pdf)
- 外壳与开孔。Sensirion 2024 最推荐的设计（无需过滤膜时）：隔墙挡住被加热的空气并减小死区；角落上的大开口加强换气、降低整机自热；传感器周围铣槽；外壳上若干缝既换气又作保护。没有气流时响应变慢。死区要小，传感器腔与其余壳体分开。 — [Sensirion Design Guide, 2024](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)
- 外壳与开孔。Bosch HS006：壳内挡板挡住热对流；挡板加大开口形成小死区；让确定方向的环境气流过传感器。不推荐大死区且气流打不中传感器，也不推荐开口相对死区太小。传感器尽量靠近环境空气；器件角落或靠近器件边缘有利。单开口不如有定向气流。通风孔方向与气流一致。这些条款没有配套的度数。同一份文档 5.3 节又写“不建议把传感器放在 PCB 边缘附近”，该条与按键机械应力、锚点并列，和 5.2 节“靠近器件边缘”不是同一句话；文档没有解释二者如何同时满足。热点（高功耗 IC）要保持合理距离。温度变化快于 3.0 °C/s 时，指向另一份应用笔记 BST-BMP280-AN004，该笔记需向 Bosch 索取，本次未取得正文。金属盖上方净空至少 0.1 mm。 — [BST-BME280-HS006-00](https://www.bosch-sensortec.com/media/boschsensortec/downloads/handling_soldering_mounting_instructions/bst-bme280-hs006.pdf)
- 外壳与开孔。SEN5x（2021-06）：进气口与出气口应直接通到环境空气，并用密封把它们和机内空腔隔开，避免抽到机内空气。通道宜短，且不要限制流量。外部风速大于 1 m/s 时应把传感器与该气流隔离开（这是颗粒物流量，不是温度误差度数）。热源引起的对流会加热传感器，因此建议放在热源下方。全包外壳时不要盖住整个传感器表面，以免过热。避免阳光直射造成温度梯度。模块自身自热已由内部算法补偿，额外热源的偏移“过大”时性能下降，度数未给。 — [SEN5x mechanical guidelines](https://sensirion.com/media/documents/546FBC5B/61E9586E/Sensirion_Mechanical_Design_and_Assembly_Guidelines_SEN5x.pdf)
- 差分/第二颗传感器。SNOAA01：若要更精确，可在热源旁再放一颗传感器，用两颗的温差去推环境温度。这需要一个把 ΔT 关联到环境温度的模型，且随系统而变。文档没有给出该模型或剩余误差。 — [SNOAA01](https://www.ti.com/lit/ab/snoaa01/snoaa01.pdf)
- 上拉电阻热。SNOA986A：SDA、SCL、ALERT 上拉大于 5 kΩ，并放在距 TMP116/117 至少 10 mm 处。TMP117 数据手册的自热减低条款写的是上拉大于 2 kΩ，并避免总线被其他器件频繁占用。两处阈值不同，都没有给出电阻造成的度数。 — [SNOA986A](https://www.ti.com/lit/an/snoa986a/snoa986a.pdf)；[TMP117 datasheet](https://www.ti.com/lit/ds/symlink/tmp117.pdf)
- 安装柱。在本次阅读的 Sensirion、Bosch、TI、ADI、ST、Espressif 文档中，没有把机械 standoff（把传感器板用支柱抬离主板）写成温度设计建议。最接近的结构是 TI/ST 的边缘连接器和 Sensirion/TI 的柔性板。

### Inferences

- “远程探头”在这些笔记里不是医用导线热敏电阻，而是：柔性尾巴、边缘连接器上的小传感器板，或 SEN5x 这种自带风道的模块。对 SHT/BME 这种必须接触空气的传感器，远程化的目的是切断铜热路径，同时仍把感湿孔露在环境空气里。
- Bosch“器件边缘”（为了接触空气）和“不要靠近 PCB 边缘”（与机械应力条款写在一起）需要在布局时分开处理：空气口可以在外壳边缘，传感器铜皮仍离开拼板边和螺钉锚点。文档自己没有给出折中尺寸。

### Gaps

- 未找到厂商对 standoff 高度、支柱材料或由此减少多少 °C 的建议。
- BST-BMP280-AN004（快速温度变化）本次没有公开全文，不能引用其中的修正量。
- SEN5x“过大温度偏移”没有阈值。

## 应用笔记在布局改动前后引用的误差量级

### Takeaway

公开笔记里，能对上“改版前后差多少度”的主要是 TI 的槽宽热像：约 0.8 mm 槽时读数约 38.5 °C，约 1.8 mm 槽时约 35.5 °C，相差约 3 °C；原文没有在同一句里给出这两张图对应的真实空气温度，所以不能把 38.5 °C 直接写成“误差”。传感器芯片自热的量化在几十毫摄氏度。整机相对房间空气“高几度”，只在 2017 年 BSEC 示例里出现，其中 5 °C 是代码示例参数，不是测量结果。

### Cited Findings

- SNOAA01：0.8 mm 宽切口的温度读数约 38.5 °C，1.8 mm 宽切口约 35.5 °C，用来说明更大的隔离间隙会改变环境温度读数。句子没有给出该热像的参考空气温度，也没有写成“误差从 A 降到 B”。 — [SNOAA01, July 2018](https://www.ti.com/lit/ab/snoaa01/snoaa01.pdf)
- SNOA966B：无隔离的 Layout A 受功率电阻影响，因而影响环境温度读数；带轮廓铣槽、过孔和两层铜皮的 Layout C“更接近参考温度”。15.24 mm 以外，把气隙从 1.52 mm 增到 2.54 mm“没有显示出很大的温度差别”。正文没有列出曲线上的具体度数；图是试样结果，热源为功率电阻，板放在约 11 in × 10 in × 7 in 的塑料盒内模拟静止空气。距离建议见上一节的表，表本身不是误差。 — [SNOA966B](https://www.ti.com/lit/an/snoa966b/snoa966b.pdf)
- TMP117 数据手册：上述 410 µW 工况下静止空气自热约 40 m°C（25 °C），约 52 m°C（150 °C）。这是传感器自己的功耗，不是主板热源的偏差，也不是“开槽之前/之后”。 — [TMP117 datasheet Rev. D](https://www.ti.com/lit/ds/symlink/tmp117.pdf)
- SNOA986A：典型 53 µW（3.3 V、8 次平均、1 次/秒）。静止空气热阻 260–320 m°C/mW。平均功耗 < 0.1 mW 时自热可忽略。另有一组油浴、焊接应力数据：导热焊盘不焊接时，最坏偏移只有 15 m°C。这是焊接应力，不是空气温度偏高，不要和板热偏移混用。热垫焊上并压在铜面上时热阻 75 m°C/mW，不焊为 140 m°C/mW（64 mil 硬板，导热膏）。 — [SNOA986A](https://www.ti.com/lit/an/snoa986a/snoa986a.pdf)
- BSEC 集成指南（2017-11-16）：对照参考温度计后，示例板“高了几度”。紧接着的代码示例把偏移参数设为 5.0f，原文写的是 “for example”（例如减去 5 度），不是该示例板的测量值，也不是 BME680 的典型规格。恒定负载、自热近似恒定时，把这个偏移交给 BSEC，温度减去它，湿度一并修正。 — [BST-BME680-AN009-45](https://afe.smartnydom.pl/pl/konfiguracja/konfiguracja-czujnikow/bosch-bmx/BST-BME680-AN008-45x.pdf)
- Sensirion 2024：只量化了温度误差对湿度的传递（90 %RH 下 1 °C → 约 5 %RH），没有量化开槽或柔性板前后传感器本身少偏多少 °C。自热示意图没有刻度。SEN5x 补偿后的模块规格是 ±0.45 °C 典型 / ±0.7 °C 最大（15–30 °C、50 %RH），默认补偿针对模块放在木桌上、远离其他热源和气流的条件；装进整机后要重新标定 offset、slope 和时间常数。应用笔记告诉用户用参考温度计在稳态下求差，再写入 0x60B2，但没有公布一个标准整机的“改前/改后”度数。补偿式为 `T_comp = T + slope × T + offset`，offset 的 int16 比例因子 200（即 LSB = 0.005 °C），slope 比例因子 10000，时间常数单位为秒。 — [Design Guide, 2024](https://sensirion.com/media/documents/FC5BED84/662B494D/Sensirion_Humidity_Temperature_Design_Guide.pdf)；[Temperature Acceleration and Compensation Instructions for SEN5x](https://sensirion.com/media/documents/9B9DE2A7/61E957EB/Sensirion_Temperature_Acceleration_and_Compensation_Instructions_SEN.pdf)；[Datasheet SEN5x](https://sensirion.com/media/documents/6791EFA0/62A1F68F/Sensirion_Datasheet_Environmental_Node_SEN5x.pdf)
- Bosch HS006 与 BME280/BME680 数据手册：占空比、开槽、气流都没有配套的“改前 x °C、改后 y °C”。数据手册只写“通常高于环境温度”。

### Inferences

- 若只引用厂商原文，不能声称“开隔离槽一般能把 2 °C 误差降到 0.5 °C”之类的改版收益。唯一清楚的布局前后温差是 TI 热像上约 3 °C（38.5 °C 对 35.5 °C），而且缺参考空气温度。
- 芯片自热（约 0.04 °C 量级）和板/外壳热（Bosch 示例中的“几度”）必须分开补偿。前者用降低占空比即可压掉；后者即使用开槽也常留下残余，厂商因此提供偏移寄存器或 BSEC 热源输入。

### Gaps

- SNOA966B 各布局曲线的具体读数只在图里，文本提取没有给出，本次不把图上的点估成数字。
- 未找到 Sensirion SHT 或 Bosch BME 的公开 A/B 布局实验（同一块板，开槽前/后相对参考温度计的度数）。
- 未使用博客或开源库里的“高几度、默认减去 x °C”。那些数字不是厂商测量。

## 哪些做法是常规第一步，哪些少用或更贵？

### Takeaway

常规第一步是布局和占空比，不增加物料：远离热源、放在进风侧或器件边缘、切断铜皮并铣槽、外壳小死区大开口、传感器降到 1 Hz 或单次测量，然后在稳态下减一个常数偏移。柔性板、边缘连接器小主板、第二颗传感器建模、带风扇的补偿模块，是热路径仍不够时的加强手段；厂商要么写成“若可行”，要么承认更占面积或更贵。安装柱没有进入厂商清单。

### Cited Findings

- 第一步、多家重复、且不要求新零件：
  - 远离 MCU、无线、显示、电源；放在角落、边缘或进风口；热源在上方时把传感器放在下方，避免对流热空气（Sensirion 2024；TI SNOA967A / SNOAA01；Bosch HS006 5.5；SEN5x 2021）。
  - 薄走线、去掉多余铜、传感器周围铣槽或隔离岛（Sensirion；Bosch 图 2 与图 5；TI 2.3 节；ST 称这是“最常见且容易”）。
  - 降低占空比。Bosch：活动时间不超过 10%。TI：单次转换，或 8 次平均加 1 秒周期以消除约 40 m°C 的自热。SHT3x：最高 10 次/秒才提示可能自热。ST：降低占空比以避免传感器自热。
  - 外壳：小死区、大开口、挡住已被加热的空气、不要从机内空腔抽气（Sensirion 2024 图 17；Bosch 图 3；SEN5x 密封进/出风口）。
  - 残余偏移用软件常数，而不是再改一版结构。BSEC 在自热近似恒定时减去一个温度偏移并修正湿度（2017 示例参数 5 °C，见上节）。SEN5x 用 0x60B2 的 offset / slope / 时间常数，默认补偿只覆盖模块自身。TMP117 有温度偏移寄存器，分辨率 7.8125 m°C，出厂复位为 0，供系统校准把偏移加到结果上。Sensirion 2024：设计良好之后仍可能有残余自热，用算法补偿，且必须同时补偿 RH。
- 加强、但不是第一刀：
  - 穿孔分区：ST 写明只比开槽略好，通常还要加大 PCB。TI 把它当作隔离岛的替代，并用于 TMP116 EVM。
  - 柔性板：Sensirion 称为热传导“显著降低”的办法，图中是相对铣槽方案的“更精细”版本。TI 用它减小热质量。ST 写热阻高得多。这是额外的 FPC 物料和连接器。
  - 边缘连接器上的独立传感器板：TI 称为高效；ST 承认热阻高，但连接器体积大。属于少一个一体化板、多一个组件的做法。
  - 双传感器 ΔT 模型：SNOAA01 要求按应用建模，没有通用系数。比开槽更少见。
  - 不焊导热焊盘、阻焊开窗、板子竖放：TI 写进 SNOA966B 结论，成本低，但是装配和结构约束，不是所有贴片库的默认焊盘。
  - SEN5x 一类自带风扇和出厂自热补偿的模块：默认补偿只在“木桌、远离热源和强气流”时落在规格内；整机仍要改参数。风扇/激光是热源本身，所以模块用算法补，而不是靠传感器芯片低功耗。这是产品架构，不是在现有 SHT 旁铣一条槽。
- 方向不要做反。TI SNOA967A 第 3 节和 ADI AN-892：若目标是测 MCU/电源的温度，就要共地、靠近、过孔把热引过来。那套做法会故意把环境传感器做成“读高”。环境空气与元件温度是两套相反的布局。
- AN-892 关于“µA 级自热不必担心”是更早的说法。它和 2017–2024 年的 TI/Bosch/Sensirion 不矛盾：芯片自热确实小；整机偏高来自别的热源。不要用 AN-892 否定开槽。

### Inferences

- 对“已经高 1–2 °C”的室内空气产品，厂商路径是先用开槽和进风把偏差压到一个较稳的常数，再在软件里减掉。硬件把偏差变成常数，软件才能用一个偏移；Wi-Fi 占空比或充电状态一变，Sensirion 的示意图表明偏移会再跳一截，单一常数就不够。
- 柔性板和独立小主板是在铜热路径切不断时才上的步骤。ST 把开槽放在第一位、把边缘连接器放在体积代价最高的一级，是本次唯一明确排出成本/常用顺序的原文。

### Gaps

- 没有厂商价格或“百分之多少的设计会用到柔性板”的统计。常用与少用的排序来自 ST 的措辞（最常见、略好、若可以、体积大）以及其他笔记把柔性/边缘连接器写成可选加强，而不是来自市场调查。
- 未找到把 standoff 列为第一步或列为少用手段的厂商原文。
- Espressif 没有给出与 SHT/BME 配套的热布局步骤，因此不能把某条 ESP32 走线规则写成温度惯例。
