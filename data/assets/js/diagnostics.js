// A ZIP with stored entries needs no compression library. File names are ASCII,
// the three device files are small, and offsets and sizes fit in 32 bits.
function archive(files) {
    const items = [], directory = [];
    let offset = 0, size = 0;
    for (const [filename, data] of files) {
        const name = new TextEncoder().encode(filename);
        let crc = -1;
        for (const byte of data) {
            crc ^= byte;
            for (let bit = 0; bit < 8; bit++) crc = (crc >>> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
        }
        const local = new DataView(new ArrayBuffer(30));
        local.setUint32(0, 0x04034b50, true);
        local.setUint16(4, 20, true);
        local.setUint16(12, 33, true); // DOS epoch
        local.setUint32(14, ~crc, true);
        local.setUint32(18, data.length, true);
        local.setUint32(22, data.length, true);
        local.setUint16(26, name.length, true);
        items.push(local, name, data);

        const entry = new DataView(new ArrayBuffer(46));
        entry.setUint32(0, 0x02014b50, true);
        entry.setUint16(4, 20, true);
        new Uint8Array(entry.buffer).set(new Uint8Array(local.buffer, 4), 6);
        entry.setUint32(42, offset, true);
        directory.push(entry, name);
        offset += 30 + name.length + data.length;
        size += 46 + name.length;
    }
    const end = new DataView(new ArrayBuffer(22));
    end.setUint32(0, 0x06054b50, true);
    end.setUint16(8, files.length, true);
    end.setUint16(10, files.length, true);
    end.setUint32(12, size, true);
    end.setUint32(16, offset, true);
    return new Blob([...items, ...directory, end], {type:"application/zip"});
}

export async function diagnostics() {
    const files = [];
    for (const [path, name] of [["diagnose","diagnostics.json"], ["log/debug","log.csv"], ["log/access","log-access.txt"]]) {
        try {
            files.push([name, new TextEncoder().encode(await api(path))]);
        } catch (error) {
            if (path === "diagnose" || ![400, 404].includes(error.status)) throw error;
        }
    }
    const link = document.createElement("a");
    link.href = URL.createObjectURL(archive(files));
    link.download = "PandaGarage-Diagnostics.zip";
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 30000);
}
