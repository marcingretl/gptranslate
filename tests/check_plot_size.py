#!/usr/bin/env python3
"""Check libgretl's terminal-independent plot-size metadata in Agg."""
import io
import pathlib
import runpy
import subprocess
import sys
import tempfile

import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from PIL import Image

executor, mode = sys.argv[1:]
fixtures = pathlib.Path(__file__).resolve().parent
basic = (fixtures / 'basic.gp').read_text(encoding='utf-8')
plain = '\n'.join(line for line in basic.splitlines()
                  if not line.startswith(('set term', 'set output'))) + '\n'


def translate(directory, text, valid=True):
    source = directory / 'size.gp'
    target = directory / 'size.py'
    source.write_text(text, encoding='utf-8')
    target.unlink(missing_ok=True)
    result = subprocess.run([executor, '--output', str(target), str(source)],
                            capture_output=True, text=True)
    if not valid:
        assert result.returncode != 0, text
        assert not target.exists(), text
        return None
    assert result.returncode == 0, result.stderr
    return target


def check(directory, text, expected, *, axes=None, legend=False, grows=False):
    target = translate(directory, text)
    try:
        ns = runpy.run_path(str(target))
        fig = ns['fig']
        fig.canvas.draw()
        size = fig.canvas.get_width_height()
        assert fig.dpi == 100
        if grows:
            assert size[0] > expected[0] and size[1] == expected[1], size
        else:
            assert size == expected, (size, expected)
            # Check the raster output too, not just Figure.get_size_inches().
            with io.BytesIO() as data:
                fig.savefig(data, format='png', dpi='figure', bbox_inches=None)
                data.seek(0)
                with Image.open(data) as image:
                    assert image.size == expected, (image.size, expected)
        if axes is not None:
            assert len(fig.axes) == axes
        if legend:
            key = fig.axes[0].get_legend()
            assert key is not None
            assert len(key.get_texts()) == 94
            assert key._ncols > 1
    finally:
        plt.close('all')


with tempfile.TemporaryDirectory(prefix='gptranslate-size-') as tmp:
    directory = pathlib.Path(tmp)
    if mode == 'single':
        # 1004 pixels expose floating-point truncation at 100 DPI.
        for w, h in [(1200, 800), (1600, 600), (1004, 1004), (1237, 719)]:
            check(directory, f'# plot-size: {w},{h}\n' + plain, (w, h), axes=1)
    elif mode == 'terminal':
        check(directory, plain, (800, 600), axes=1)
        check(directory, 'set terminal pngcairo size 900,650\n' + plain,
              (900, 650), axes=1)
        # Metadata wins independently of source order.
        check(directory, '# plot-size: 1200,800\n' + basic, (1200, 800), axes=1)
        check(directory, 'set terminal pngcairo size 900,650\n'
              '# plot-size: 1200,800\n' + plain, (1200, 800), axes=1)
    elif mode == 'grid':
        text = (fixtures / 'gridplot-layout.gp').read_text(encoding='utf-8')
        check(directory, '# plot-size: 1237,719\n' + text, (1237, 719), axes=6)
        # Panel-local metadata must not replace the figure-level size.
        text = text.replace("set title 'First panel'",
                            "# plot-size: 300,200\nset title 'First panel'")
        check(directory, '# plot-size: 1237,719\n' + text, (1237, 719), axes=6)
        check(directory, text, (900, 650), axes=6)
    elif mode == 'positioned':
        text = (fixtures / 'multiplot-positioned.gp').read_text(encoding='utf-8')
        check(directory, '# plot-size: 1004,719\n' + text, (1004, 719), axes=2)
    elif mode == 'panplot':
        text = (fixtures / 'panplot.gp').read_text(encoding='utf-8')
        check(directory, text, (800, 600), legend=True, grows=True)
        check(directory, 'set terminal pngcairo size 1200,800\n' + text,
              (1200, 800), legend=True, grows=True)
        check(directory, '# plot-size: 1200,800\n' + text, (1200, 800), legend=True)
        check(directory, '# plot-size: 1200,400\n' + text, (1200, 400), legend=True)
    elif mode == 'invalid':
        for size in ['0,800', '800,0', '-1,800', '800', '800,600 trailing',
                     '999999999999999999999,600']:
            translate(directory, '# plot-size: ' + size + '\n' + plain, valid=False)
    elif mode == 'data-comments':
        # The comment belongs to named data, not the document metadata.
        text = '$data << EOD\n# plot-size: 300,200\n1 2\n2 3\nEOD\n'
        text += 'plot $data using 1:2 with lines notitle\n'
        check(directory, text, (800, 600), axes=1)
    else:
        raise ValueError(mode)
