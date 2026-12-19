include("$(PORT_DIR)/boards/manifest.py")

# 板端 WiFi CMSIS-DAP 服务；冻结进固件，因此不需要在 vfs 文件系统上
# 另放一份（也省去导入时的源码解析）。
module("wifi_dap.py", base_path="$(MPY_DIR)", opt=3)

# 板级默认文件模板（首次初始化 VFS 时写入 main.py）。
freeze("modules")
