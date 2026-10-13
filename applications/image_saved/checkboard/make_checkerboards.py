from pathlib import Path

from reportlab.lib.colors import Color
from reportlab.lib.pagesizes import A4
from reportlab.lib.units import mm
from reportlab.pdfgen import canvas


ROOT = Path(__file__).resolve().parent
PAGE_W, PAGE_H = A4
SQUARE = 20 * mm
COLS, ROWS = 10, 13  # 9 x 12 inner corners


def color(rgb):
    return Color(*(channel / 255.0 for channel in rgb))


def draw_board(pdf, x, y, light, dark):
    for row in range(ROWS):
        for col in range(COLS):
            rgb = light if (row + col) % 2 == 0 else dark
            pdf.setFillColor(color(rgb))
            pdf.rect(x + col * SQUARE,
                     y + (ROWS - row - 1) * SQUARE,
                     SQUARE, SQUARE, stroke=0, fill=1)
    # No outer border: the perimeter is defined only by the edge squares.


def make_pdf(filename, title, light, dark):
    pdf = canvas.Canvas(str(ROOT / filename), pagesize=A4)
    pdf.setTitle(title)
    x = (PAGE_W - COLS * SQUARE) / 2
    y = (PAGE_H - ROWS * SQUARE) / 2
    pdf.setFillColor(Color(0, 0, 0))
    pdf.setFont("Helvetica-Bold", 12)
    pdf.drawCentredString(PAGE_W / 2, PAGE_H - 11 * mm, title)
    pdf.setFont("Helvetica", 8)
    pdf.drawCentredString(
        PAGE_W / 2, PAGE_H - 16 * mm,
        "10 x 13 squares | 9 x 12 inner corners | square size 20 mm | A4 portrait",
    )
    draw_board(pdf, x, y, light, dark)
    pdf.showPage()
    pdf.save()


def main():
    make_pdf(
        "scheme_1_white_medium_gray.pdf",
        "Scheme 1 - white + medium gray",
        (245, 245, 245), (110, 110, 110),
    )
    make_pdf(
        "scheme_2_light_green_gray_green.pdf",
        "Scheme 2 - light green + gray green",
        (190, 220, 190), (100, 135, 100),
    )
    make_pdf(
        "scheme_3_light_gray_medium_gray.pdf",
        "Scheme 3 - light gray + medium gray",
        (220, 220, 220), (100, 100, 100),
    )


if __name__ == "__main__":
    main()
