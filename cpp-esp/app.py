# EcoWatt Cloud API (Flask Example)

from flask import Flask, request, jsonify
import struct
import datetime

app = Flask(__name__)

UPLOADS = []
# Simple register map for simulator
SIM_REGISTERS = {}
SIM_EXCEPTIONS = set()

def decompress_delta_payload(data: bytes):
    """
    Decompresses the binary delta-encoded payload from the device.
    Format:
      [timestamp_base (4 bytes, uint32, seconds)]
      [reg_addr (1 byte)]
      [value_base (4 bytes, float32 LE)]
      then repeating:
      [delta_t (2 bytes, uint16, seconds)][delta_v (4 bytes, int32, value*100)]
    """
    print(f"[DEBUG] decompress_delta_payload: received {len(data)} bytes")
    if len(data) < 9:
        print("[DEBUG] decompress_delta_payload: data too short")
        return []

    base_ts, base_reg, base_val = struct.unpack('<IBf', data[:9])
    print(f"[DEBUG] decompress_delta_payload: base_ts={base_ts}, base_reg={base_reg}, base_val={base_val}")
    samples = [{'timestamp': int(base_ts), 'reg_addr': base_reg, 'value': round(float(base_val), 3)}]

    prev_ts = base_ts
    prev_val = base_val

    offset = 9
    idx = 1
    while offset + 6 <= len(data):
        delta_t, delta_v_scaled = struct.unpack('<Hi', data[offset:offset+6])
        new_ts = int(prev_ts + (delta_t * 1000))
        new_val = float(prev_val + (delta_v_scaled / 100.0))
        print(f"[DEBUG] decompress_delta_payload: sample {idx} delta_t={delta_t}, delta_v_scaled={delta_v_scaled}, new_ts={new_ts}, new_val={new_val}")
        samples.append({'timestamp': new_ts, 'reg_addr': base_reg, 'value': round(new_val, 3)})
        prev_ts, prev_val = new_ts, new_val
        offset += 6
        idx += 1
    print(f"[DEBUG] decompress_delta_payload: total samples={len(samples)}")
    return samples

@app.route('/api/upload', methods=['POST'])
def upload():
    # Authentication removed for testing
    compressed_payload = request.data
    device_id = request.headers.get('device-id') or request.headers.get('Device-ID') or 'Unknown-Device'
    print(f"[DEBUG] /api/upload called: device_id={device_id}, payload_bytes={len(compressed_payload)}")

    try:
        reconstructed_samples = decompress_delta_payload(compressed_payload)
        print(f"[DEBUG] /api/upload: decompressed {len(reconstructed_samples)} samples")
        for i, sample in enumerate(reconstructed_samples):
            print(f"[DEBUG] /api/upload: sample {i}: {sample}")
    except Exception as e:
        print(f"[ERROR] /api/upload: decompression failed: {e}")
        reconstructed_samples = []

    timestamp = datetime.datetime.now().isoformat()
    UPLOADS.append({
        'timestamp': timestamp,
        'device_id': device_id,
        'bytes': len(compressed_payload),
        'samples': reconstructed_samples
    })
    print(f"[DEBUG] /api/upload: upload recorded at {timestamp}")
    return jsonify({'status': 'success', 'received': len(compressed_payload)})

@app.route('/api/uploads', methods=['GET'])
def get_uploads():
    return jsonify(UPLOADS)

def compute_crc(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 0x0001:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc & 0xFFFF

@app.route('/api/inverter/read', methods=['POST'])
def inverter_read():
    # Authentication removed for testing
    # Expecting JSON: {"frame": "<HEX>"}
    j = request.get_json(silent=True)
    if not j or 'frame' not in j:
        return jsonify({'error': 'no frame provided'}), 400
    hex_frame = j['frame']
    try:
        data = bytes.fromhex(hex_frame)
    except Exception:
        return jsonify({'error': 'invalid hex'}), 400

    # Parse request: slave, func, addr_hi, addr_lo, qty_hi, qty_lo, CRClo, CRChi
    if len(data) < 8:
        return jsonify({'error': 'frame too short'}), 400
    slave = data[0]
    func = data[1]
    # Respond with fixed values for testing
    if func == 0x03:
        # For simplicity, return num_registers from request and fill with incremental values
        num_regs = (data[4] << 8) | data[5]
        start_addr = (data[2] << 8) | data[3]
        # Check for simulated exception
        if start_addr in SIM_EXCEPTIONS:
            # Build exception frame: slave, func|0x80, excode, CRC
            payload = bytearray()
            payload.append(slave)
            payload.append(0x83)  # 0x03 | 0x80
            payload.append(0x02)  # example exception code
            crc = compute_crc(payload)
            payload.append(crc & 0xFF)
            payload.append((crc >> 8) & 0xFF)
            return jsonify({'frame': payload.hex().upper()})
        byte_count = num_regs * 2
        payload = bytearray()
        payload.append(slave)
        payload.append(0x03)
        payload.append(byte_count)
        # Fill registers with realistic inverter values based on API documentation
        for i in range(num_regs):
            addr = start_addr + i
            if addr in SIM_REGISTERS:
                val = SIM_REGISTERS[addr]
            else:
                if addr == 0:      # Vac1 /L1 Phase voltage (230V * 10 = 2300)
                    val = 2300
                elif addr == 1:    # Iac1 /L1 Phase current (2.5A * 10 = 25)
                    val = 25
                elif addr == 2:    # Fac1 /L1 Phase frequency (50Hz * 100 = 5000)
                    val = 5000
                elif addr == 3:    # Vpv1 /PV1 input voltage (320V * 10 = 3200)
                    val = 3200
                elif addr == 4:    # Vpv2 /PV2 input voltage (315V * 10 = 3150)
                    val = 3150
                elif addr == 5:    # Ipv1 /PV1 input current (8.5A * 10 = 85)
                    val = 85
                elif addr == 6:    # Ipv2 /PV2 input current (8.2A * 10 = 82)
                    val = 82
                elif addr == 7:    # Inverter internal temperature (35°C * 10 = 350)
                    val = 350
                elif addr == 8:    # Export power percentage (75% * 1 = 75)
                    val = 75
                elif addr == 9:    # Pac L /Inverter current output power (1850W * 1 = 1850)
                    val = 1850
                else:
                    val = (i + 1) * 10
            payload.append((val >> 8) & 0xFF)
            payload.append(val & 0xFF)
        crc = compute_crc(payload)
        payload.append(crc & 0xFF)
        payload.append((crc >> 8) & 0xFF)
        return jsonify({'frame': payload.hex().upper()})
    else:
        return jsonify({'error': 'unsupported function in sim'}), 400

@app.route('/api/inverter/write', methods=['POST'])
def inverter_write():
    # Authentication removed for testing
    j = request.get_json(silent=True)
    if not j or 'frame' not in j:
        return jsonify({'error': 'no frame provided'}), 400
    hex_frame = j['frame']
    try:
        data = bytes.fromhex(hex_frame)
    except Exception:
        return jsonify({'error': 'invalid hex'}), 400

    # Echo back the request as a successful write with correct CRC
    if len(data) >= 6:
        core = data[:-2]
        crc = compute_crc(core)
        resp = bytearray(core)
        resp.append(crc & 0xFF)
        resp.append((crc >> 8) & 0xFF)
        return jsonify({'frame': resp.hex().upper()})
    return jsonify({'error': 'frame too short'}), 400

@app.route('/api/inverter/config', methods=['POST'])
def inverter_config():
    # Authentication removed for testing
    # Accept JSON: {"registers": {addr: value, ...}, "exceptions": [addr,...] }
    j = request.get_json(silent=True)
    if not j:
        return jsonify({'error': 'invalid json'}), 400
    regs = j.get('registers')
    if regs:
        for k, v in regs.items():
            try:
                addr = int(k)
                SIM_REGISTERS[addr] = int(v)
            except Exception:
                pass
    ex = j.get('exceptions')
    if ex is not None:
        SIM_EXCEPTIONS.clear()
        for a in ex:
            try:
                SIM_EXCEPTIONS.add(int(a))
            except Exception:
                pass
    return jsonify({'status': 'ok', 'registers': SIM_REGISTERS, 'exceptions': list(SIM_EXCEPTIONS)})

if __name__ == '__main__':
    app.run(host='0.0.0.0', port=8080)
