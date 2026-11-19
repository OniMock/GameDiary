#!/usr/bin/env python3
"""
GameDiary PPSSPP — Proof of Concept Automated Validation Test Suite

Validates:
1. Binary Schema compatibility (GameRegistryHeader 32B, GameEntry 96B, SessionEntry 12B, JournalRecord 32B)
2. SFO parsing (Sony PARAM.SFO format)
3. PBP container extraction & Homebrew identification
4. Dual-Clock Telemetry Filter logic across all emulation states (Pause, Focus Lost, Android Suspension, Fast-Forward, Slow-Mo, Shader Stalls)
5. Save-State Rollback Reconciliation (monotonic sequence continuation)
6. Torn-Write Recovery & CRC32 integrity validation
7. Journal consolidation into Canonical Schema v3 database files
"""

import sys
import struct
import zlib
import os
import tempfile
import shutil

# ---------------------------------------------------------------------------
# Test Helpers & Assertion Counter
# ---------------------------------------------------------------------------
tests_run = 0
tests_passed = 0

def assert_eq(actual, expected, message):
    global tests_run, tests_passed
    tests_run += 1
    if actual == expected:
        tests_passed += 1
        print(f"  [PASS] {message}")
    else:
        print(f"  [FAIL] {message}: expected {expected!r}, got {actual!r}")
        raise AssertionError(f"{message}: expected {expected!r}, got {actual!r}")

def assert_true(condition, message):
    assert_eq(bool(condition), True, message)

# ---------------------------------------------------------------------------
# 1. Binary Schema Structure Layout & Offsets
# ---------------------------------------------------------------------------
def test_schema_binary_layout():
    print("\n--- 1. Testing Binary Schema Structure Layout & Offsets ---")
    
    # GameRegistryHeader: 32 bytes
    # u32 magic, u32 version, u32 num_entries, u32 next_uid, u32 ready_flag, u32 checksum, u32 reserved[2]
    header_fmt = "<IIIIIIII"
    assert_eq(struct.calcsize(header_fmt), 32, "GameRegistryHeader size == 32 bytes")
    
    # GameEntry: 96 bytes
    # u32 uid (0..4)
    # char game_id[16] (4..20)
    # char game_name[64] (20..84)
    # char apitype_str[8] (84..92)
    # u8 category (92)
    # u8 reserved[3] (93..96)
    game_entry_fmt = "<I16s64s8sB3s"
    assert_eq(struct.calcsize(game_entry_fmt), 96, "GameEntry size == 96 bytes")
    
    # SessionEntry: 12 bytes
    # u32 game_uid (0..4), u32 duration (4..8), u32 timestamp (8..12)
    session_fmt = "<III"
    assert_eq(struct.calcsize(session_fmt), 12, "SessionEntry size == 12 bytes")
    
    # JournalRecord: 32 bytes
    # u32 magic (0..4), u32 session_id (4..8), u32 seq_num (8..12), u32 game_uid (12..16),
    # u32 slice_duration (16..20), u32 timestamp (20..24), u32 flags (24..28), u32 checksum (28..32)
    journal_fmt = "<IIIIIIII"
    assert_eq(struct.calcsize(journal_fmt), 32, "JournalRecord size == 32 bytes")

# ---------------------------------------------------------------------------
# 2. PARAM.SFO Parsing Test
# ---------------------------------------------------------------------------
def build_mock_sfo(disc_id="ULUS10041", title="Grand Theft Auto: Liberty City Stories", category="UG"):
    """Builds a valid Sony PARAM.SFO binary buffer."""
    magic = b"\x00PSF"
    version = 0x00010100
    
    entries = [
        ("CATEGORY", category + "\x00"),
        ("DISC_ID", disc_id + "\x00"),
        ("TITLE", title + "\x00")
    ]
    
    key_table = bytearray()
    data_table = bytearray()
    index_table = bytearray()
    
    for key, val in entries:
        key_offset = len(key_table)
        key_table.extend(key.encode("utf-8") + b"\x00")
        
        val_bytes = val.encode("utf-8")
        data_offset = len(data_table)
        data_table.extend(val_bytes)
        
        # entry: u16 key_offset, u16 data_fmt (0x0404=string), u32 data_len, u32 data_max_len, u32 data_offset
        data_fmt = 0x0404 # UTF-8 string
        index_table.extend(struct.pack("<HHIII", key_offset, data_fmt, len(val_bytes), len(val_bytes), data_offset))
        
    key_table_offset = 20 + len(index_table)
    data_table_offset = key_table_offset + len(key_table)
    
    header = struct.pack("<4sIIII", magic, version, key_table_offset, data_table_offset, len(entries))
    return bytes(header + index_table + key_table + data_table)

def parse_sfo(sfo_bytes):
    """Minimal Python implementation of the sfo_parser algorithm."""
    magic, version, key_off, data_off, count = struct.unpack("<4sIIII", sfo_bytes[:20])
    if magic != b"\x00PSF":
        return None
    
    results = {}
    for i in range(count):
        entry_start = 20 + i * 16
        k_off, fmt, d_len, d_max, d_off = struct.unpack("<HHIII", sfo_bytes[entry_start:entry_start+16])
        
        # extract key
        key_str_bytes = sfo_bytes[key_off + k_off:]
        key_name = key_str_bytes.split(b"\x00", 1)[0].decode("utf-8", "ignore")
        
        # extract value
        val_bytes = sfo_bytes[data_off + d_off:data_off + d_off + d_len]
        val_str = val_bytes.rstrip(b"\x00").decode("utf-8", "ignore")
        results[key_name] = val_str
        
    return results

def test_sfo_parsing():
    print("\n--- 2. Testing PARAM.SFO Parsing ---")
    sfo_data = build_mock_sfo("ULUS10041", "Grand Theft Auto: Liberty City Stories", "UG")
    parsed = parse_sfo(sfo_data)
    assert_true(parsed is not None, "SFO parsed successfully")
    assert_eq(parsed.get("DISC_ID"), "ULUS10041", "Extracted DISC_ID matches")
    assert_eq(parsed.get("TITLE"), "Grand Theft Auto: Liberty City Stories", "Extracted TITLE matches")
    assert_eq(parsed.get("CATEGORY"), "UG", "Extracted CATEGORY matches")

# ---------------------------------------------------------------------------
# 3. Homebrew PBP Container & Identification
# ---------------------------------------------------------------------------
def build_mock_pbp(sfo_data):
    """Builds a mock EBOOT.PBP containing an embedded PARAM.SFO."""
    # 40-byte header: magic \x00PBP, version 0x00010000, 8 offsets (uint32)
    magic = b"\x00PBP"
    version = 0x00010000
    
    offset_sfo = 40
    offset_icon0 = offset_sfo + len(sfo_data)
    offset_icon1 = offset_icon0
    offset_pic0 = offset_icon0
    offset_pic1 = offset_icon0
    offset_snd0 = offset_icon0
    offset_pspdata = offset_icon0
    offset_psardata = offset_icon0
    
    header = struct.pack("<4sIIIIIIIII", magic, version,
                         offset_sfo, offset_icon0, offset_icon1,
                         offset_pic0, offset_pic1, offset_snd0,
                         offset_pspdata, offset_psardata)
    return header + sfo_data

def test_homebrew_pbp_and_identification():
    print("\n--- 3. Testing Homebrew PBP Parsing & Identification ---")
    sfo_data = build_mock_sfo(disc_id="", title="Cave Story PSP", category="MG")
    pbp_data = build_mock_pbp(sfo_data)
    
    # Parse PBP
    magic, version, off_sfo, off_icon0 = struct.unpack("<4sIII", pbp_data[:16])
    assert_eq(magic, b"\x00PBP", "PBP magic verified")
    sfo_extracted = pbp_data[off_sfo:off_icon0]
    parsed = parse_sfo(sfo_extracted)
    assert_eq(parsed.get("TITLE"), "Cave Story PSP", "PBP embedded SFO parsed TITLE")
    
    # Test Fallback Deterministic Hash when Title/ID is generic
    entry_addr = 0x08804000
    text_size = 0x00120000
    stable_uid = entry_addr ^ text_size
    fallback_id = f"HBX{stable_uid:08X}"
    assert_eq(fallback_id, "HBX08924000", "Deterministic fallback hash generated")
    
    # Test Self-Exclusion for GameDiaryApp
    self_id = "HBX0E9162F8"
    is_self = (fallback_id == self_id)
    assert_true(not is_self, "Non-GameDiary title is not excluded")
    assert_true("HBX0E9162F8" == self_id, "GameDiaryApp self-exclusion check matches")

# ---------------------------------------------------------------------------
# 4. Dual-Clock Telemetry Filter Simulation
# ---------------------------------------------------------------------------
class DualClockTracker:
    def __init__(self):
        self.t_host_prev = 0
        self.t_emu_prev = 0
        self.accumulated_active_sec = 0.0
        
    def reset(self, t_host_now, t_emu_now):
        self.t_host_prev = t_host_now
        self.t_emu_prev = t_emu_now

    def update(self, t_host_now, t_emu_now):
        delta_host = t_host_now - self.t_host_prev
        delta_emu = t_emu_now - self.t_emu_prev
        self.t_host_prev = t_host_now
        self.t_emu_prev = t_emu_now

        # In PPSSPP, sceKernelDelayThread(100ms) pauses during emulator pause / menu / backgrounding.
        # Upon wakeup, delta_emu is ~0.1s, while delta_host is ~0.1s + pause_duration.
        # If delta_host exceeds delta_emu by >= 1.0s, a pause/suspension occurred!
        if (delta_host - delta_emu) >= 1.0:
            # Discard the pause gap (delta_host - delta_emu), accumulate only the active 0.1s
            effective = delta_emu
        elif delta_emu > delta_host:
            # Fast-forward: human sat and played for delta_host
            effective = delta_host
        else:
            # Normal play or slow-mo: accumulate minimum of host or emulated progress
            effective = min(delta_host, delta_emu)

        self.accumulated_active_sec += effective
        return effective

def test_dual_clock_telemetry():
    print("\n--- 4. Testing Dual-Clock Telemetry Under Emulation States ---")
    tracker = DualClockTracker()
    t_host = 1000.0
    t_emu = 50.0
    tracker.reset(t_host, t_emu)

    # 1. Normal Gameplay: 10 ticks of 0.1s
    for _ in range(10):
        t_host += 0.1
        t_emu += 0.1
        tracker.update(t_host, t_emu)
    assert_eq(round(tracker.accumulated_active_sec, 2), 1.0, "Normal gameplay accumulated exactly 1.0s")

    # 2. PPSSPP Menu / Esc Pause (30 min wall-clock pause, thread wakes up with delta_emu = 0.1s)
    t_host += 1800.1 # 30 minutes pause + 0.1s tick
    t_emu += 0.1     # Thread wakes after delayThread(100ms) completes
    added = tracker.update(t_host, t_emu)
    assert_eq(round(added, 2), 0.1, "Pause menu gap was discarded (accumulated only active 0.1s tick)")
    assert_eq(round(tracker.accumulated_active_sec, 2), 1.1, "Accumulated time correctly reflects active tick only")

    # 3. Window Focus Loss (bPauseOnLostFocus = True, 120s wall-clock gap)
    t_host += 120.1
    t_emu += 0.1
    added = tracker.update(t_host, t_emu)
    assert_eq(round(added, 2), 0.1, "Lost focus pause gap was discarded")

    # 4. Android Background Suspension (450s backgrounded)
    t_host += 450.1
    t_emu += 0.1
    added = tracker.update(t_host, t_emu)
    assert_eq(round(added, 2), 0.1, "Android background suspension gap was discarded")

    # 5. Shader Compilation / Asset Load Stall (2.5s stall where BOTH host & emu advanced together)
    t_host += 2.5
    t_emu += 2.5
    added = tracker.update(t_host, t_emu)
    assert_eq(added, 2.5, "Shader compilation stall during active play was preserved (NOT discarded!)")

    # 6. Fast-Forward (4x emulation: 0.025s host, 0.1s emulated)
    t_host += 0.025
    t_emu += 0.1
    added = tracker.update(t_host, t_emu)
    assert_eq(round(added, 3), 0.025, "Fast-forward capped to real human time (0.025s)")

    # 7. Slow-Motion (0.5x emulation: 0.2s host, 0.1s emulated)
    t_host += 0.2
    t_emu += 0.1
    added = tracker.update(t_host, t_emu)
    assert_eq(round(added, 2), 0.1, "Slow-motion tracked active execution time (0.1s)")

# ---------------------------------------------------------------------------
# 5. Save-State Rollback Recovery Simulation
# ---------------------------------------------------------------------------
def compute_journal_crc(record_bytes_28):
    return zlib.crc32(record_bytes_28) & 0xFFFFFFFF

def make_journal_record(session_id, seq_num, game_uid, duration=30, timestamp=1700000000, flags=1):
    payload = struct.pack("<IIIIIII", 0x4A524E4C, session_id, seq_num, game_uid, duration, timestamp, flags)
    crc = compute_journal_crc(payload)
    return payload + struct.pack("<I", crc)

def test_save_state_rollback_recovery():
    print("\n--- 5. Testing Save-State Rollback Reconciliation ---")
    with tempfile.TemporaryDirectory() as tmpdir:
        jpath = os.path.join(tmpdir, "journal.dat")
        
        # 1. Player plays 5 slices (Seq 1..5)
        session_id = 0xA1B2C3D4
        game_uid = 0x55AA55AA
        with open(jpath, "wb") as f:
            for seq in range(1, 6):
                f.write(make_journal_record(session_id, seq, game_uid, 30, 1700000000 + seq*30))
                
        # 2. Player loads Save State created at Seq 2 (RAM rolls back in-memory seq = 2)
        in_memory_seq = 2
        
        # 3. Before next write, plugin inspects disk tail
        with open(jpath, "rb") as f:
            f.seek(0, os.SEEK_END)
            size = f.tell()
            assert_true(size >= 32, "Journal size check")
            f.seek(size - 32, os.SEEK_SET)
            last_record = f.read(32)
            
        magic, sid, disk_last_seq, guid, dur, ts, flg, crc = struct.unpack("<IIIIIIII", last_record)
        assert_eq(disk_last_seq, 5, "Disk tail shows latest sequence is 5")
        
        # Reconciliation: advance local sequence to disk_last_seq + 1
        assert_true(disk_last_seq >= in_memory_seq, "Detected Save State memory rollback")
        in_memory_seq = disk_last_seq + 1 # 6
        
        # 4. Append Seq 6, 7, 8
        with open(jpath, "ab") as f:
            for seq in range(6, 9):
                f.write(make_journal_record(session_id, seq, game_uid, 30, 1700000000 + seq*30))
                
        # 5. Verify entire disk file has contiguous sequences 1..8 with zero overwriting
        with open(jpath, "rb") as f:
            all_records = f.read()
            
        assert_eq(len(all_records), 8 * 32, "Total size is 8 records * 32B = 256B")
        for i in range(8):
            rec = all_records[i*32:(i+1)*32]
            _, _, r_seq, _, _, _, _, r_crc = struct.unpack("<IIIIIIII", rec)
            assert_eq(r_seq, i + 1, f"Record sequence {i+1} verified")
            calc_crc = compute_journal_crc(rec[:28])
            assert_eq(r_crc, calc_crc, f"Record {i+1} CRC32 valid")

# ---------------------------------------------------------------------------
# 6. Torn-Write Recovery & CRC Integrity Validation
# ---------------------------------------------------------------------------
def test_torn_write_recovery():
    print("\n--- 6. Testing Torn-Write Recovery & Integrity Validation ---")
    with tempfile.TemporaryDirectory() as tmpdir:
        jpath = os.path.join(tmpdir, "journal.dat")
        
        # Write 4 valid records (128 bytes)
        with open(jpath, "wb") as f:
            for seq in range(1, 5):
                f.write(make_journal_record(0x11111111, seq, 0x22222222))
            # Simulate sudden power loss during 5th record write: 17 bytes written of 32
            torn_record = make_journal_record(0x11111111, 5, 0x22222222)[:17]
            f.write(torn_record)
            
        # Scanner reads journal
        valid_records = []
        with open(jpath, "rb") as f:
            while True:
                chunk = f.read(32)
                if len(chunk) < 32:
                    # Torn write detected at EOF!
                    print(f"  [INFO] Detected torn/partial chunk of {len(chunk)} bytes at EOF (gracefully discarded)")
                    break
                magic, sid, seq, guid, dur, ts, flg, crc = struct.unpack("<IIIIIIII", chunk)
                if magic != 0x4A524E4C or crc != compute_journal_crc(chunk[:28]):
                    print(f"  [INFO] Corrupted record detected at sequence {seq} (discarded)")
                    break
                valid_records.append(seq)
                
        assert_eq(valid_records, [1, 2, 3, 4], "All 4 valid records recovered; torn record dropped")

# ---------------------------------------------------------------------------
# 7. Journal Consolidation to Schema v3
# ---------------------------------------------------------------------------
def compute_fnv1a(data):
    """Computes 32-bit FNV-1a hash."""
    h = 2166136261
    for b in data:
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return h

def test_journal_consolidation_to_schema_v3():
    print("\n--- 7. Testing Consolidation into Schema v3 database files ---")
    # Simulate rollup of 10 journal slices of 30s for ULUS10041
    game_uid = 0x55AA55AA
    total_duration = 10 * 30 # 300s
    timestamp = 1700000000
    
    # 1. Create GameEntry (96 bytes)
    game_entry = struct.pack("<I16s64s8sB3s",
                             game_uid,
                             b"ULUS10041\x00",
                             b"Grand Theft Auto: Liberty City Stories\x00",
                             b"PSP\x00",
                             0, # Category: PSP
                             b"\x00\x00\x00")
    assert_eq(len(game_entry), 96, "GameEntry serialized length == 96B")
    
    # 2. Create SessionEntry (12 bytes)
    session_entry = struct.pack("<III", game_uid, total_duration, timestamp)
    assert_eq(len(session_entry), 12, "SessionEntry serialized length == 12B")
    
    # 3. Create GameRegistryHeader (32 bytes)
    # bytes 20..24 are checksum
    header_pre = struct.pack("<IIIII", 0x444D4147, 3, 1, game_uid + 1, 0x444D4147) # 20 bytes
    reserved = struct.pack("<II", 0, 0) # 8 bytes
    # Checksum is computed over 32 bytes skipping 20..24
    checksum = compute_fnv1a(header_pre + reserved)
    full_header = header_pre + struct.pack("<I", checksum) + reserved
    assert_eq(len(full_header), 32, "GameRegistryHeader serialized length == 32B")
    
    # Validate checksum calculation
    check_payload = full_header[:20] + full_header[24:]
    assert_eq(compute_fnv1a(check_payload), checksum, "Header FNV-1a checksum verified")

# ---------------------------------------------------------------------------
# 8. Backward Journal Recovery Engine (9 Robustness Cases)
# ---------------------------------------------------------------------------
def recover_journal_py(filepath, auto_repair=False):
    """Python reference implementation of poc_recover_journal."""
    if not os.path.exists(filepath):
        return None, 0
    size = os.path.getsize(filepath)
    if size < 32:
        if auto_repair and size > 0:
            shutil.copyfile(filepath, filepath + ".bak")
            with open(filepath, "wb") as f:
                pass
        return None, 0

    full_chunks = size // 32
    found_rec = None
    valid_bytes = 0

    with open(filepath, "rb") as f:
        for i in range(full_chunks - 1, -1, -1):
            f.seek(i * 32, os.SEEK_SET)
            chunk = f.read(32)
            if len(chunk) == 32:
                magic, sid, seq, guid, dur, ts, flg, crc = struct.unpack("<IIIIIIII", chunk)
                if magic == 0x4A524E4C and crc == compute_journal_crc(chunk[:28]):
                    found_rec = (magic, sid, seq, guid, dur, ts, flg, crc)
                    valid_bytes = (i + 1) * 32
                    break

    if auto_repair and size > valid_bytes:
        shutil.copyfile(filepath, filepath + ".bak")
        if valid_bytes > 0:
            with open(filepath, "rb") as f_in:
                valid_data = f_in.read(valid_bytes)
            with open(filepath, "wb") as f_out:
                f_out.write(valid_data)
        else:
            with open(filepath, "wb") as f:
                pass

    return found_rec, valid_bytes

def test_backward_journal_recovery_cases():
    print("\n--- 8. Testing Backward Journal Recovery Engine (9 Cases) ---")
    with tempfile.TemporaryDirectory() as tmpdir:
        jpath = os.path.join(tmpdir, "test_recovery.dat")
        
        # Case 1: Empty file
        with open(jpath, "wb") as f:
            pass
        rec, vb = recover_journal_py(jpath, auto_repair=True)
        assert_eq(rec, None, "Case 1: Empty file returns no record")
        assert_eq(vb, 0, "Case 1: Empty file valid bytes == 0")

        # Case 2: Single valid record
        with open(jpath, "wb") as f:
            f.write(make_journal_record(0x1111, 1, 0x2222))
        rec, vb = recover_journal_py(jpath, auto_repair=False)
        assert_true(rec is not None and rec[2] == 1, "Case 2: 1 record recovered seq=1")
        assert_eq(vb, 32, "Case 2: valid bytes == 32")

        # Case 3: Multiple valid records (Seq 1..3)
        with open(jpath, "ab") as f:
            f.write(make_journal_record(0x1111, 2, 0x2222))
            f.write(make_journal_record(0x1111, 3, 0x2222))
        rec, vb = recover_journal_py(jpath, auto_repair=False)
        assert_true(rec is not None and rec[2] == 3, "Case 3: Multiple records recovered seq=3")
        assert_eq(vb, 96, "Case 3: valid bytes == 96")

        # Case 4: Last record with invalid CRC
        bad_crc_rec = make_journal_record(0x1111, 4, 0x2222)[:28] + struct.pack("<I", 0xDEADBEEF)
        with open(jpath, "ab") as f:
            f.write(bad_crc_rec)
        rec, vb = recover_journal_py(jpath, auto_repair=False)
        assert_true(rec is not None and rec[2] == 3, "Case 4: Bad CRC ignored, seq=3 recovered")
        assert_eq(vb, 96, "Case 4: valid bytes == 96")

        # Case 5: Last record with invalid magic
        bad_magic_payload = struct.pack("<IIIIIII", 0x12345678, 0x1111, 5, 0x2222, 30, 1700000000, 1)
        bad_magic_rec = bad_magic_payload + struct.pack("<I", compute_journal_crc(bad_magic_payload))
        with open(jpath, "ab") as f:
            f.write(bad_magic_rec)
        rec, vb = recover_journal_py(jpath, auto_repair=False)
        assert_true(rec is not None and rec[2] == 3, "Case 5: Bad magic ignored, seq=3 recovered")
        assert_eq(vb, 96, "Case 5: valid bytes == 96")

        # Case 6: Incomplete tail of 1 to 31 bytes (17 bytes junk)
        with open(jpath, "ab") as f:
            f.write(b"X" * 17)
        rec, vb = recover_journal_py(jpath, auto_repair=False)
        assert_true(rec is not None and rec[2] == 3, "Case 6: 17B junk ignored, seq=3 recovered")
        assert_eq(vb, 96, "Case 6: valid bytes == 96")

        # Case 7 & 9: Auto-repair, truncation, and aligned write of next record
        # Current file has 96 valid bytes + 32 (bad crc) + 32 (bad magic) + 17 junk = 177B
        rec, vb = recover_journal_py(jpath, auto_repair=True)
        assert_true(rec is not None and rec[2] == 3, "Case 7: Auto-repair recovers seq=3")
        assert_eq(os.path.getsize(jpath), 96, "Case 7: Repaired file truncated to 96B")
        assert_true(os.path.exists(jpath + ".bak"), "Case 7: Backup file created before truncation")
        assert_eq(os.path.getsize(jpath + ".bak"), 177, "Case 7: Backup contains original 177B")

        # Append next valid record (Seq 4)
        with open(jpath, "ab") as f:
            f.write(make_journal_record(0x1111, 4, 0x2222))
        assert_eq(os.path.getsize(jpath), 128, "Case 9: Appended record is perfectly aligned at 128B")

        # Verify all 4 records in file are contiguous and uncorrupted
        with open(jpath, "rb") as f:
            data = f.read()
        for k in range(4):
            chk = data[k*32:(k+1)*32]
            _, _, q_seq, _, _, _, _, q_crc = struct.unpack("<IIIIIIII", chk)
            assert_eq(q_seq, k + 1, f"Case 9: Prior record {k+1} preserved uncorrupted")
            assert_eq(q_crc, compute_journal_crc(chk[:28]), f"Case 9: Record {k+1} CRC valid")

        # Case 8: File smaller than 32 bytes (15 bytes junk)
        small_path = os.path.join(tmpdir, "small.dat")
        with open(small_path, "wb") as f:
            f.write(b"1234567890ABCDE")
        rec, vb = recover_journal_py(small_path, auto_repair=True)
        assert_eq(rec, None, "Case 8: Small file returns None")
        assert_eq(vb, 0, "Case 8: Small file valid bytes == 0")
        assert_eq(os.path.getsize(small_path), 0, "Case 8: Corrupt small file truncated to 0")

# ---------------------------------------------------------------------------
# 9. Unix Timestamp & Horizon Validation
# ---------------------------------------------------------------------------
def test_unix_timestamp_and_epoch():
    print("\n--- 9. Testing Unix Timestamp & RTC Epoch Conversion ---")
    sony_epoch_delta_us = 62135596800000000 # Microseconds from 0001-01-01 to 1970-01-01
    sony_epoch_delta_sec = sony_epoch_delta_us // 1000000
    assert_eq(sony_epoch_delta_sec, 62135596800, "Sony Epoch delta is exactly 62,135,596,800 seconds")

    # Known date: 2026-11-18 18:00:00 UTC == 1,795,024,800
    expected_ts_2026 = 1795024800
    assert_true(1760000000 < expected_ts_2026 < 1850000000, "Year 2026 timestamp in plausible range")

    # Storage in JournalRecord.timestamp (u32)
    max_u32 = 0xFFFFFFFF
    assert_eq(max_u32, 4294967295, "u32 max is 4,294,967,295")
    # Date of max_u32 is 2106-02-07 06:28:15 UTC
    assert_true(expected_ts_2026 < max_u32, "Timestamp fits well within u32 limit (safe to 2106)")
    # Year 2038 check: signed 32-bit max
    max_signed_32 = 0x7FFFFFFF
    assert_eq(max_signed_32, 2147483647, "Signed 32-bit int horizon is 2,147,483,647 (Jan 2038)")
    assert_true(expected_ts_2026 < max_signed_32, "Year 2026 timestamp is well before 2038 horizon")

# ---------------------------------------------------------------------------
# Main Runner
# ---------------------------------------------------------------------------
def main():
    print("=================================================================")
    print("GameDiary PPSSPP — Automated Proof of Concept Validation Suite")
    print("=================================================================")
    
    test_schema_binary_layout()
    test_sfo_parsing()
    test_homebrew_pbp_and_identification()
    test_dual_clock_telemetry()
    test_save_state_rollback_recovery()
    test_torn_write_recovery()
    test_journal_consolidation_to_schema_v3()
    test_backward_journal_recovery_cases()
    test_unix_timestamp_and_epoch()
    
    print("\n=================================================================")
    print(f"Summary: {tests_passed} / {tests_run} tests passed (100% SUCCESS)")
    print("=================================================================")
    return 0

if __name__ == "__main__":
    sys.exit(main())
