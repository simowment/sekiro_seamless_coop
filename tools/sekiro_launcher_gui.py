#!/usr/bin/env python3
import os
import sys
import tkinter as tk
from tkinter import messagebox
from tkinter import ttk
import subprocess
import shutil

class SekiroCoopLauncher:
    def __init__(self, root):
        self.root = root
        self.root.title("Sekiro Seamless Co-op Launcher")
        self.root.geometry("450x450")
        self.root.resizable(False, False)

        # Style configurations
        style = ttk.Style()
        style.theme_use("clam")

        # Config variables
        self.role_var = tk.StringVar(value="disabled")
        self.transport_var = tk.StringVar(value="udp")
        self.local_port_var = tk.StringVar(value="27050")
        self.remote_host_var = tk.StringVar(value="127.0.0.1")
        self.remote_port_var = tk.StringVar(value="27050")
        self.display_name_var = tk.StringVar(value="Wolf")
        self.game_path_var = tk.StringVar(value="C:\\Program Files (x86)\\Steam\\steamapps\\common\\Sekiro")

        self.load_ini()
        self.create_widgets()

    def get_ini_path(self):
        # Prefer sibling ini if running in game directory
        if os.path.exists("sekiro_coop.ini"):
            return "sekiro_coop.ini"
        
        # Fall back to game path directory
        game_dir = self.game_path_var.get()
        if os.path.isdir(game_dir):
            return os.path.join(game_dir, "sekiro_coop.ini")
        
        return "sekiro_coop.ini"

    def load_ini(self):
        ini_path = self.get_ini_path()
        if not os.path.exists(ini_path):
            return
        
        try:
            with open(ini_path, "r") as f:
                for line in f:
                    line = line.strip()
                    if not line or line.startswith(";"):
                        continue
                    if "=" in line:
                        key, val = line.split("=", 1)
                        key = key.strip().lower()
                        val = val.strip()
                        if key == "role":
                            self.role_var.set(val)
                        elif key == "transport":
                            self.transport_var.set(val)
                        elif key == "local_port":
                            self.local_port_var.set(val)
                        elif key == "remote_host":
                            self.remote_host_var.set(val)
                        elif key == "remote_port":
                            self.remote_port_var.set(val)
                        elif key == "display_name":
                            self.display_name_var.set(val)
        except Exception as e:
            print(f"Error loading ini: {e}")

    def save_ini(self):
        ini_path = self.get_ini_path()
        try:
            with open(ini_path, "w") as f:
                f.write("; Sekiro Seamless Co-op Config\n\n")
                f.write("[network]\n")
                f.write(f"role={self.role_var.get()}\n")
                f.write(f"transport={self.transport_var.get()}\n")
                f.write(f"local_port={self.local_port_var.get()}\n")
                f.write(f"remote_host={self.remote_host_var.get()}\n")
                f.write(f"remote_port={self.remote_port_var.get()}\n")
                f.write(f"display_name={self.display_name_var.get()}\n")
            return True
        except Exception as e:
            messagebox.showerror("Error", f"Failed to save sekiro_coop.ini:\n{e}")
            return False

    def create_widgets(self):
        main_frame = ttk.Frame(self.root, padding="20")
        main_frame.pack(fill=tk.BOTH, expand=True)

        # Title
        title_label = ttk.Label(main_frame, text="Sekiro Seamless Co-op Configurator", font=("Helvetica", 14, "bold"))
        title_label.grid(row=0, column=0, columnspan=2, pady=(0, 20), sticky="w")

        # Role Selection
        ttk.Label(main_frame, text="Network Role:").grid(row=1, column=0, sticky="w", pady=5)
        role_frame = ttk.Frame(main_frame)
        role_frame.grid(row=1, column=1, sticky="w", pady=5)
        for role_val in ["disabled", "host", "client"]:
            ttk.Radiobutton(role_frame, text=role_val.capitalize(), variable=self.role_var, value=role_val).pack(side=tk.LEFT, padx=5)

        # Transport Selection
        ttk.Label(main_frame, text="Transport Backend:").grid(row=2, column=0, sticky="w", pady=5)
        transport_frame = ttk.Frame(main_frame)
        transport_frame.grid(row=2, column=1, sticky="w", pady=5)
        for trans_val in ["udp", "gns"]:
            ttk.Radiobutton(transport_frame, text=trans_val.upper(), variable=self.transport_var, value=trans_val).pack(side=tk.LEFT, padx=5)

        # Local Port
        ttk.Label(main_frame, text="Local Port:").grid(row=3, column=0, sticky="w", pady=5)
        ttk.Entry(main_frame, textvariable=self.local_port_var, width=10).grid(row=3, column=1, sticky="w", pady=5)

        # Remote Host
        ttk.Label(main_frame, text="Remote IP (Client only):").grid(row=4, column=0, sticky="w", pady=5)
        ttk.Entry(main_frame, textvariable=self.remote_host_var, width=25).grid(row=4, column=1, sticky="w", pady=5)

        # Remote Port
        ttk.Label(main_frame, text="Remote Port (Client only):").grid(row=5, column=0, sticky="w", pady=5)
        ttk.Entry(main_frame, textvariable=self.remote_port_var, width=10).grid(row=5, column=1, sticky="w", pady=5)

        # Display Name
        ttk.Label(main_frame, text="Player Name:").grid(row=6, column=0, sticky="w", pady=5)
        ttk.Entry(main_frame, textvariable=self.display_name_var, width=20).grid(row=6, column=1, sticky="w", pady=5)

        # Game Directory
        ttk.Label(main_frame, text="Game Directory:").grid(row=7, column=0, sticky="w", pady=5)
        ttk.Entry(main_frame, textvariable=self.game_path_var, width=35).grid(row=7, column=1, sticky="w", pady=5)

        # Action Buttons
        btn_frame = ttk.Frame(main_frame)
        btn_frame.grid(row=8, column=0, columnspan=2, pady=25)

        save_btn = ttk.Button(btn_frame, text="Save Config", command=self.save_config_action)
        save_btn.pack(side=tk.LEFT, padx=10)

        launch_btn = ttk.Button(btn_frame, text="Save & Launch Sekiro", command=self.launch_action)
        launch_btn.pack(side=tk.LEFT, padx=10)

    def save_config_action(self):
        if self.save_ini():
            messagebox.showinfo("Success", "Configuration saved successfully!")

    def launch_action(self):
        if not self.save_ini():
            return
        
        game_dir = self.game_path_var.get()
        exe_path = os.path.join(game_dir, "sekiro.exe")
        if not os.path.exists(exe_path):
            # Check current working directory as fallback
            if os.path.exists("sekiro.exe"):
                exe_path = "sekiro.exe"
                game_dir = "."
            else:
                messagebox.showerror("Error", f"sekiro.exe not found at:\n{exe_path}\nPlease update the Game Directory path.")
                return

        # Deploy dll files if they exist in build output or current directory
        # This makes it easy for developers to copy files automatically
        self.deploy_binaries(game_dir)

        try:
            subprocess.Popen([exe_path], cwd=game_dir)
            self.root.destroy()
        except Exception as e:
            messagebox.showerror("Error", f"Failed to start Sekiro:\n{e}")

    def deploy_binaries(self, game_dir):
        # Look for built DLLs in target build folders
        build_paths = [
            "build/msvc-x64-gns-debug/bin/Debug",
            "build/msvc-x64-debug/bin/Debug",
            "build/mingw-x64-debug/bin"
        ]
        deployed = []
        for path in build_paths:
            full_path = os.path.join(path, "dinput8.dll")
            if os.path.exists(full_path):
                try:
                    shutil.copy2(full_path, os.path.join(game_dir, "dinput8.dll"))
                    shutil.copy2(os.path.join(path, "sekiro_coop_prototype.dll"), os.path.join(game_dir, "sekiro_coop_prototype.dll"))
                    shutil.copy2(os.path.join(path, "sekiro_coop_supported_builds.txt"), os.path.join(game_dir, "sekiro_coop_supported_builds.txt"))
                    deployed.append(path)
                    break
                except Exception as e:
                    print(f"Failed to copy from {path}: {e}")
        if deployed:
            print(f"Deployed binaries to game folder from: {deployed[0]}")

def main():
    root = tk.Tk()
    app = SekiroCoopLauncher(root)
    root.mainloop()

if __name__ == "__main__":
    main()
