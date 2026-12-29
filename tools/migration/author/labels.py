"""Text textures for the native menu. Package labels are always treated as plain text."""

from io import BytesIO
from pathlib import Path


class Labels:
    def __init__(self, script):
        from PIL import ImageFont
        self.script = script
        self.cache = {}
        fonts = ("C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/arial.ttf",
                 "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")
        path = next((p for p in fonts if Path(p).is_file()), None)
        self.font = ImageFont.truetype(path, 24) if path else ImageFont.load_default(size=24)

    def image(self, label, width=620, accent=False):
        from PIL import Image, ImageDraw
        text = " ".join(str(label)[:256].split())
        identity = text, width, accent
        if identity in self.cache:
            return self.cache[identity]
        image = Image.new("RGBA", (width, 46), (0, 0, 0, 0))
        draw = ImageDraw.Draw(image)
        draw.rounded_rectangle((0, 0, width - 1, 45), 8, fill=(29, 51, 70, 247) if accent else (22, 28, 38, 245))
        if draw.textlength(text, self.font) > width - 32:
            left, right = 0, len(text)
            while right - left > 1:
                split = (left + right) // 2
                if draw.textlength(text[:split] + "…", self.font) > width - 32:
                    right = split
                else:
                    left = split
            text = text[:left] + "…"
        draw.text((16, 21), text, font=self.font, anchor="lm", fill=(225, 246, 255, 255))
        buffer = BytesIO()
        image.save(buffer, format="PNG")
        resource = self.script.resource(buffer.getvalue(), kind="png")
        self.cache[identity] = resource
        return resource
