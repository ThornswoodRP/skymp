'use strict';
// Thornswood #7582. Builds test_page_frame_native.cpp against the real
// PageFrame.h and runs it, then reads DX11RenderHandler.cpp for the shape
// that keeps memory to two pictures: CEF's paint only hands the picture and
// what changed of it to PageFrame, the frame uploads that part on the
// immediate context, and no deferred context is left to queue a picture per
// paint.
const fs = require('node:fs'), path = require('node:path'), os = require('node:os'), cp = require('node:child_process');
const root = path.join(__dirname, '../../..');
const headers = path.join(root, 'skyrim-platform/src/tilted/ui');
if (!fs.existsSync(path.join(headers, 'PageFrame.h'))) throw Error('PageFrame.h missing');

let failed = 0;
function check(what, ok) {
  console.log((ok ? 'ok   ' : 'FAIL ') + what);
  if (!ok) failed++;
}

const work = fs.mkdtempSync(path.join(os.tmpdir(), 'thornswood-native-pageframe-'));
try {
  const fixture = path.join(__dirname, 'test_page_frame_native.cpp');
  const exe = path.join(work, process.platform === 'win32' ? 'pageframe.exe' : 'pageframe');
  const {command: compiler, env} = require('./cxx').compiler();
  const args = process.platform === 'win32'
    ? ['/nologo', '/EHsc', '/std:c++17', '/I' + headers, '/Fe:' + exe, '/Fo:' + path.join(work, 'pageframe.obj'), fixture]
    : ['-std=c++17', '-Wall', '-Wextra', '-I' + headers, fixture, '-o', exe];
  const build = cp.spawnSync(compiler, args, {encoding: 'utf8', cwd: work, env});
  process.stdout.write(build.stdout || ''); process.stderr.write(build.stderr || '');
  if (build.error) throw build.error;
  check('the fixture builds', build.status === 0);
  if (build.status === 0) {
    const run = cp.spawnSync(exe, [], {encoding: 'utf8'});
    process.stdout.write(run.stdout || ''); process.stderr.write(run.stderr || '');
    check(
      'the fixture runs: a thousand paints before a frame hold two pictures, the newest is taken once, a small change hands over a small part, the texture is always the page, the popup is drawn over it',
      run.status === 0 && /PageFrame ok/.test(run.stdout || ''));
  }
} finally {
  fs.rmSync(work, {recursive: true, force: true});
}

const cpp = fs.readFileSync(path.join(headers, 'DX11RenderHandler.cpp'), 'utf8');
const h = fs.readFileSync(path.join(headers, 'DX11RenderHandler.h'), 'utf8');
const paint = cpp.slice(cpp.indexOf('void DX11RenderHandler::OnPaint('), cpp.indexOf('void DX11RenderHandler::Upload('));
check('OnPaint hands the page and the popup to PageFrame', /m_frame\.Page\(/.test(paint) && /m_frame\.Popup\(/.test(paint));
check('  with the parts CEF says changed',
      /dirtyRects/.test(paint) &&
        /m_frame\.Page\([\s\S]*?, changed\)/.test(paint));
check('OnPaint maps nothing and uploads nothing',
      !/->Map\(|UpdateSubresource\(|Upload\(/.test(paint));
check('no deferred context is made or flushed', !/CreateDeferredContext|FinishCommandList|ExecuteCommandList/.test(cpp) && !/m_pContext\b/.test(h));
check(
  'the frame puts only the parts that changed into the texture, on the immediate context',
  /m_frame\.Take\(/.test(cpp) &&
    /m_pImmediateContext->UpdateSubresource\(m_pTexture\.Get\(\), 0, &box/
      .test(cpp) &&
    !/->Map\(/.test(cpp));
const render = cpp.slice(cpp.indexOf('void DX11RenderHandler::Render('), cpp.indexOf('void DX11RenderHandler::Reset('));
check('Render uploads once a frame', /Upload\(\);/.test(render));

if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');
