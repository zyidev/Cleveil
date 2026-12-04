# Cleveil

**中文** ｜ [English](README.en.md)

![Platform](https://img.shields.io/badge/platform-Windows%2010%20%2F%2011-0078D6?logo=windows&logoColor=white)
![C++](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Qt](https://img.shields.io/badge/Qt-6%20Widgets-41CD52?logo=qt&logoColor=white)
![License](https://img.shields.io/badge/license-MIT-blue)

Windows 程序卸载与残留清理工具。安装包见 [Releases](https://github.com/zyidev/Cleveil/releases) 的 `Cleveil-1.2.3-win64-setup.exe`，默认装到 `Program Files\Cleveil`，**安装时需要管理员权限**。从 1.2.2 及更早的 per-user 安装升级时，请先卸载旧版本。



## 目录

- [一、功能一览](#一功能一览)
- [二、构建](#二构建)
- [三、许可证与免责声明](#三许可证与免责声明)

---

## 一、功能一览

- **扫描**：合并注册表、MSI、应用商店包、OEM 驱动包、服务和安装器卸载文件，同一程序只占一行并标出来源。快捷方式、EXE 版本信息和目录快照用于识别绿色软件，默认不显示，也不能直接卸载。
- **卸载**：正常卸载、静默卸载、强制卸载，以及可中途停止的批量向导。
- **残留清理**：扫描注册表、目录、快捷方式、服务和计划任务。文件进回收站，注册表先导出备份。运行库等系统共享组件默认不可卸载。
- **其它**：安装监控（含应用商店包）、CSV / HTML 导出。

---

## 二、构建

环境要求：

| 组件 | 版本（本项目实测） |
| --- | --- |
| Visual Studio | 2022 / 2026，需"使用 C++ 的桌面开发"工作负载（MSVC 19.5x） |
| Qt | 6.10 及以上，MSVC 套件（实测 6.11.1 `msvc2022_64`） |
| CMake | 3.21+（实测 3.30.5） |
| Ninja | 1.10+（实测 1.12.1） |

一键构建（脚本会自己调 `VsDevCmd.bat` 注入 MSVC 环境，不需要开"开发者命令提示符"）：

```powershell
cd Cleveil-1.2.3            # 进入项目目录（克隆/解压后的实际路径）
.\build.ps1                 # Release 构建 + windeployqt 部署 Qt 运行库
.\build.ps1 -Config Debug   # Debug 构建
.\build.ps1 -Clean          # 清空 build 后重来
```


---

## 三、许可证与免责声明

本项目以 **MIT License** 发布，见 [LICENSE](LICENSE)。

> **免责声明**：卸载与残留清理是不可逆操作，作者不对因使用本工具造成的
> 数据丢失、系统损坏或业务中断负责。

若发现文档与实现不一致，以源码为准；欢迎提 Issue 指出。
