# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# Shared drawing for the pane icons in stock 2.0.5's glass style: white ink laid over the pane at a strength
# (alpha) that is a model of position (a bright gloss region, a dimmer body, a light inner rim), on shapes drawn
# from key points measured on stock's screens.
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

INK = np.array([255.0, 253.0, 255.0])


def coverage(box, draw, k=8):
    """draw(d, T) on an L canvas over box (x0, y0, x1, y1, frame coordinates); T(x, y) maps frame -> canvas.
    Returns the 1x coverage (H, W) in 0..1"""
    x0, y0, x1, y1 = box
    W, H = (x1 - x0) * k, (y1 - y0) * k
    im = Image.new('L', (W, H), 0)
    d = ImageDraw.Draw(im)
    T = lambda x, y: ((x - x0) * k, (y - y0) * k)
    draw(d, T, k)
    a = np.asarray(im, float) / 255
    return a.reshape(y1 - y0, k, x1 - x0, k).mean(axis=(1, 3))


def soft(mask, sigma):
    """a 0..1 array blurred by sigma px"""
    im = Image.fromarray(np.clip(mask * 255, 0, 255).astype(np.uint8))
    return np.asarray(im.filter(ImageFilter.GaussianBlur(sigma)), float) / 255


def rim(cov, width=1.0):
    """inner edge of a coverage map: 1 at the outline inside the shape, fading inwards over width px"""
    inner = soft((cov > 0.5).astype(float), width)
    return np.clip(cov - np.clip((inner - 0.5) * 2, 0, 1), 0, 1)


def grid(box):
    x0, y0, x1, y1 = box
    Y, X = np.mgrid[y0:y1, x0:x1].astype(float)
    return X + 0.5, Y + 0.5


def composite(ground, cov, alpha, ink=INK):
    a = np.clip(cov * alpha, 0, 1)[..., None]
    return ground * (1 - a) + ink * a
