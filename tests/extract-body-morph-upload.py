import re
import sys
from pathlib import Path


def extract(source, start, end):
    pattern = r"^(?P<indent>[ \t]*)" + re.escape(start) + r".*?^(?P=indent)" + re.escape(end) + r"[ \t]*$"
    match = re.search(pattern, source, re.M | re.S)
    if not match:
        raise ValueError(f"Native upload test source missing: {start}")
    return match[0].strip()


def main():
    source_path, output_path = map(Path, sys.argv[1:])
    source = source_path.read_text(encoding="utf-8")
    template = Path(__file__).with_name("body-morph-upload.cpp.in").read_text(encoding="utf-8")
    helpers = [
        ("bool HasBodyMorphVertexData(", "}"),
        ("SnapshotBinding DescribeShape(", "}"),
        ("struct VertexUpload", "};"),
        ("bool GetVertexUploads(", "}"),
        ("bool UploadVertices(", "}"),
        ("void ReplaceVertexBuffer(", "}"),
        ("bool StageVertexBuffers(", "}"),
    ]
    tasks = [
        ("NIOVTaskUpdateSkinPartition::NIOVTaskUpdateSkinPartition(RE::BSGeometry*", "}"),
        ("NIOVTaskUpdateSkinPartition::NIOVTaskUpdateSkinPartition(RE::NiSkinInstance*", "}"),
        ("void NIOVTaskUpdateSkinPartition::Run()", "}"),
    ]
    # Match the outer closing brace by its indentation. Inner braces in the
    # production functions are indented one level farther.
    def definitions(items):
        return "\n\n".join(extract(source, start, end) for start, end in items)

    output_path.write_text(
        template.replace("// PRODUCTION_UPLOAD_HELPERS", definitions(helpers))
        .replace("// PRODUCTION_UPLOAD_TASK", definitions(tasks)),
        encoding="utf-8",
    )


if __name__ == "__main__":
    main()
