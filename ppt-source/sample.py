from pptx import Presentation
from pptx.dml.color import RGBColor
from pptx.util import Inches

deck = Presentation()
deck.slide_width, deck.slide_height = Inches(12), Inches(6.75)
for color in ["FF0000","00FF00","0000FF"]:
    slide = deck.slides.add_slide(deck.slide_layouts[6])
    fill = slide.background.fill
    fill.solid()
    fill.fore_color.rgb = RGBColor.from_string(color)
deck.save("발표 예제.pptx")
