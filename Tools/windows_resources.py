"""Write the game resources into the reserved PE resource directory of a Windows Player."""

import json
import struct
import subprocess


RESERVE = (10, 18981)  # RT_RCDATA and the resource ID from CMake.
RESERVE_MARKER = b"CNOVELS_WINDOWS_RESOURCES_v1"
LANGUAGE = 0x0409
UNICODE = 1200


def _align4(size):
    return (size + 3) & ~3


class _PlayerResources:
    """Maps RVAs in the Player's existing sections and reads its original resource tree."""

    def __init__(self, data):
        self.data = data
        try:
            if data[:2] != b"MZ":
                raise ValueError("Invalid DOS header")
            pe = struct.unpack_from("<I", data, 60)[0]
            if data[pe:pe+4] != b"PE\0\0":
                raise ValueError("Invalid PE signature")
            section_count = struct.unpack_from("<H", data, pe+6)[0]
            optional_size = struct.unpack_from("<H", data, pe+20)[0]
            optional = pe+24
            self.checksum = optional+64
            magic = struct.unpack_from("<H", data, optional)[0]
            directory_start = {0x10b: 96, 0x20b: 112}.get(magic, 0)
            if not directory_start or optional_size < directory_start+24:
                raise ValueError("Invalid PE optional header")
            self.directory = optional+directory_start
            self.directory_count = struct.unpack_from("<I", data, self.directory-4)[0]
            if self.directory_count > (optional_size-directory_start)//8:
                raise ValueError("Invalid PE data-directory count")
            self.sections = []
            for index in range(section_count):
                header = optional+optional_size+40*index
                _, rva, disk_size, offset = struct.unpack_from("<4I", data, header+8)
                self.sections.append((rva, disk_size, offset))
            self.rva = self.size = self.offset = 0
            self.resources = {}
            if self.directory_count >= 3:
                self.rva, self.size = struct.unpack_from("<II", data, self.directory+16)
                if self.rva and self.size:
                    self.offset = self._file_offset(self.rva, self.size)
                    self._read_directory(0, ())
        except (struct.error, UnicodeError) as error:
            raise ValueError("Invalid Windows Player resource directory") from error

    def _file_offset(self, rva, size):
        for start, disk_size, offset in self.sections:
            relative = rva-start
            if 0 <= relative < disk_size and relative+size <= disk_size:
                position = offset+relative
                if position+size <= len(self.data):
                    return position
        raise ValueError("A Windows Player resource points outside the executable")

    def _read(self, fmt, offset):
        length = struct.calcsize(fmt)
        if offset < 0 or offset+length > self.size:
            raise ValueError("A Windows Player resource points outside its resource directory")
        return struct.unpack_from(fmt, self.data, self.offset+offset)

    def _read_directory(self, directory, parent):
        named, numeric = self._read("<HH", directory+12)
        for index in range(named+numeric):
            encoded, child = self._read("<II", directory+16+8*index)
            if encoded & 0x80000000:
                offset = encoded & 0x7fffffff
                count, = self._read("<H", offset)
                text, = self._read(f"<{count*2}s", offset+2)
                name = text.decode("utf-16-le")
            else:
                name = encoded
            key = parent+(name,)
            if len(key) < 3 and child & 0x80000000:
                self._read_directory(child & 0x7fffffff, key)
            elif len(key) == 3 and not child & 0x80000000:
                rva, size, codepage, _ = self._read("<4I", child)
                start = self._file_offset(rva, size)
                self.resources[key] = (codepage, bytes(self.data[start:start+size]))
            else:
                raise ValueError("Unexpected nesting in Windows Player resources")

    def signed(self):
        if self.directory_count < 5:
            return False
        return bool(struct.unpack_from("<II", self.data, self.directory+32)[1])

    def write(self, executable):
        content = _resource_directory(self.resources, self.rva)
        if len(content) > self.size:
            raise ValueError("The application's icon and metadata exceed the Windows Player resource space")
        self.data[self.offset:self.offset+self.size] = content.ljust(self.size, b"\0")
        struct.pack_into("<I", self.data, self.directory+20, len(content))
        struct.pack_into("<I", self.data, self.checksum, 0)
        executable.write_bytes(self.data)


def _resource_directory(resources, rva):
    tree = {}
    for (kind, identifier, language), leaf in resources.items():
        tree.setdefault(kind, {}).setdefault(identifier, {})[language] = leaf
    image = bytearray()

    def append(blob):
        image.extend(bytes(_align4(len(image))-len(image)))
        offset = len(image)
        image.extend(blob)
        return offset

    def order(name):
        return (0, name.encode("utf-16-be")) if isinstance(name, str) else (1, name)

    def directory(entries):
        ordered = sorted(entries, key=order)
        named = sum(isinstance(name, str) for name in ordered)
        offset = append(struct.pack("<IIHHHH", 0, 0, 0, 0, named, len(ordered)-named)+bytes(8*len(ordered)))
        for index, name in enumerate(ordered):
            encoded_name = name
            if isinstance(name, str):
                encoded = name.encode("utf-16-le")
                encoded_name = append(struct.pack("<H", len(encoded)//2)+encoded) | 0x80000000
            child = entries[name]
            if isinstance(child, dict):
                child_offset = directory(child) | 0x80000000
            else:
                codepage, payload = child
                payload_offset = append(payload)
                child_offset = append(struct.pack("<4I", rva+payload_offset, len(payload), codepage, 0))
            struct.pack_into("<II", image, offset+16+8*index, encoded_name, child_offset)
        return offset

    directory(tree)
    return bytes(image)


def _version_block(name, kind, value=b"", children=()):
    key = struct.pack("<3H", 0, len(value)//2 if kind == 1 else len(value), kind)
    header = key+(name+"\0").encode("utf-16-le")
    header = header.ljust(_align4(len(header)), b"\0")
    content = bytearray(header+value)
    for child in children:
        content.extend(bytes(_align4(len(content))-len(content)))
        content.extend(child)
    if len(content)>0xffff:
        raise ValueError("Windows application metadata is too long")
    struct.pack_into("<H", content, 0, len(content))
    return bytes(content)


def _version_info(name, application, version, executable, debug):
    major, minor, patch = (int(part) for part in version.split("."))
    build = application.get("buildNumber", 0)
    if any(type(part) is not int or not 0 <= part <= 0xffff for part in (major, minor, patch, build)):
        raise ValueError("Windows file version components must each fit in 0–65535")
    number_high = (major << 16) | minor
    fixed = struct.pack("<13I", 0xfeef04bd, 0x10000, number_high, (patch << 16) | build,
                        number_high, patch << 16, 0x3f, int(debug), 0x40004, 1, 0, 0, 0)
    display = application.get("displayName") or name
    fields = {
        "CompanyName": application.get("publisher") or "",
        "FileDescription": application.get("description") or display,
        "FileVersion": f"{major}.{minor}.{patch}.{build}",
        "OriginalFilename": executable.name,
        "ProductName": display,
        "ProductVersion": version,
    }
    strings = [_version_block(key, 1, (value+"\0").encode("utf-16-le")) for key, value in fields.items()]
    table = _version_block(f"{LANGUAGE:04x}{UNICODE:04x}", 1, children=strings)
    translations = _version_block("Translation", 0, struct.pack("<HH", LANGUAGE, UNICODE))
    return _version_block("VS_VERSION_INFO", 0, fixed, (
        _version_block("StringFileInfo", 1, children=(table,)),
        _version_block("VarFileInfo", 1, children=(translations,)),
    ))


def write_appearance(executable, manifest, version, icon, prepare, staging, log, *, debug=False):
    application = manifest.get("application", {})
    pe = _PlayerResources(bytearray(executable.read_bytes()))
    reserve = next((key for key, entry in pe.resources.items() if key[:2] == RESERVE and
                    entry[1].startswith(RESERVE_MARKER)), None)
    if reserve is None:
        if application:
            raise ValueError("Rebuild the Windows Player kit with this engine to apply application appearance")
        return "legacy-player"
    if pe.signed():
        raise ValueError("Use an unsigned Windows Player kit and sign the game after export")
    del pe.resources[reserve]
    for key in list(pe.resources):
        if key[0] == 16 or (icon is not None and key[0] in {3, 14}):
            del pe.resources[key]
    pe.resources[(16, 1, LANGUAGE)] = (0, _version_info(manifest["name"], application, version, executable, debug))
    if icon is not None:
        images = staging/"windows-icon"
        images.mkdir()
        with log.open("ab") as output:
            request = json.dumps({"source": str(icon), "directory": str(images)})
            subprocess.run([prepare, "--windows-icon"], input=request.encode("utf-8"), check=True,
                           stdout=output, stderr=subprocess.STDOUT, timeout=30)
        sizes = (16, 32, 48, 256)
        group = bytearray(struct.pack("<3H", 0, 1, len(sizes)))
        for identifier, size in enumerate(sizes, start=1):
            payload = (images/f"{size}.dib").read_bytes()
            pe.resources[(3, identifier, LANGUAGE)] = (0, payload)
            group.extend(struct.pack("<BBBBHHIH", size % 256, size % 256, 0, 0, 1, 32, len(payload), identifier))
        pe.resources[(14, 1, LANGUAGE)] = (0, bytes(group))
    pe.write(executable)
    return "embedded"
