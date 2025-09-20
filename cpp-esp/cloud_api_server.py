# EcoWatt Cloud API (Flask Example)

from flask import Flask, request, jsonify
import struct
import datetime

app = Flask(__name__)

UPLOADS = []

def decompress_delta_payload(data):
    """
    Decompresses the binary delta-encoded payload from the device.
    Format: [timestamp_base (4b)][reg_addr (1b)][value_base (4b)][delta_t (1b), delta_v (2b)]...
    """
    if len(data) < 9:
        return []

    # Unpack the base sample
    base_ts, base_reg, base_val = struct.unpack('<IBf', data[:9])
    samples = [{'timestamp': base_ts, 'reg_addr': base_reg, 'value': base_val}]

    prev_ts = base_ts
    prev_val = base_val
    
    # Unpack the deltas
    offset = 9
    while offset < len(data):
        delta_t, delta_v_scaled = struct.unpack('<Bh', data[offset:offset+3])
        
        new_ts = prev_ts + (delta_t * 1000)
        new_val = prev_val + (delta_v_scaled / 100.0)
        samples.append({'timestamp': new_ts, 'reg_addr': base_reg, 'value': round(new_val, 3)})
        
        prev_ts, prev_val = new_ts, new_val
        offset += 3
    return samples

@app.route('/api/upload', methods=['POST'])
def upload():
    # Milestone 3: Expecting compressed data, not encrypted.
    compressed_payload = request.data

    # Decompress the data to verify lossless recovery
    try:
        reconstructed_samples = decompress_delta_payload(compressed_payload)
        print("Decompression successful. Reconstructed samples:")
        for sample in reconstructed_samples:
            print(f"  - {sample}")
    except Exception as e:
        print(f"Decompression failed: {e}")
        reconstructed_samples = []
    
    timestamp = datetime.datetime.now().isoformat()
    UPLOADS.append({'timestamp': timestamp, 'samples': reconstructed_samples})
    return jsonify({'status': 'success', 'received': len(compressed_payload)})

@app.route('/api/uploads', methods=['GET'])
def get_uploads():
    return jsonify(UPLOADS)

if __name__ == '__main__':
    app.run(host='0.0.0.0', port=5000)
