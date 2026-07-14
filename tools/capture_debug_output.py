import ctypes
import sys

# Win32 Constants
FILE_MAP_READ = 0x0004
WAIT_OBJECT_0 = 0x00000000

kernel32 = ctypes.windll.kernel32

def main():
    # 0. Define signatures
    kernel32.CreateFileMappingW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_wchar_p]
    kernel32.CreateFileMappingW.restype = ctypes.c_void_p
    
    kernel32.MapViewOfFile.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_size_t]
    kernel32.MapViewOfFile.restype = ctypes.c_void_p

    # 1. Create DBWIN events
    ready_event = kernel32.CreateEventW(None, False, True, "DBWIN_BUFFER_READY")
    data_event = kernel32.CreateEventW(None, False, False, "DBWIN_DATA_READY")
    
    if not ready_event or not data_event:
        print(f"Error creating events: {kernel32.GetLastError()}")
        return
        
    # 2. Create File Mapping
    map_handle = kernel32.CreateFileMappingW(
        ctypes.c_void_p(-1), # INVALID_HANDLE_VALUE
        None,
        0x04, # PAGE_READWRITE
        0,
        4096,
        "DBWIN_BUFFER"
    )
    
    if not map_handle:
        print(f"Error creating file mapping: {kernel32.GetLastError()}")
        return
        
    buffer = kernel32.MapViewOfFile(map_handle, FILE_MAP_READ, 0, 0, 4096)
    if not buffer:
        print(f"Error mapping view: {kernel32.GetLastError()}")
        return
        
    print("Listening for [sekiro_coop] debug messages...", flush=True)
    
    try:
        while True:
            # Set ready event to tell processes they can write
            kernel32.SetEvent(ready_event)
            
            # Wait for data
            result = kernel32.WaitForSingleObject(data_event, 500)
            if result == WAIT_OBJECT_0:
                pid = ctypes.cast(buffer, ctypes.POINTER(ctypes.c_uint32)).contents.value
                msg_ptr = buffer + 4
                msg = ctypes.string_at(msg_ptr).decode('utf-8', errors='ignore').strip()
                
                if "[sekiro_coop]" in msg:
                    print(f"[PID {pid}] {msg}", flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        kernel32.UnmapViewOfFile(buffer)
        kernel32.CloseHandle(map_handle)
        kernel32.CloseHandle(ready_event)
        kernel32.CloseHandle(data_event)

if __name__ == "__main__":
    main()
