const frames = [
  ['Leaf Storm · Downhill', 'desktop-448-120', 'desktop-597-120', 'Sonic runs downhill towards a line of rings in Leaf Storm.'],
  ['Water Palace · Act 1', 'Story-water-act1-43', 'Story-water-act1-169', 'Sonic stands between the white columns of Water Palace.'],
  ['Leaf Storm · Vine swing', 'desktop-448-900', 'desktop-597-900', 'Sonic hangs from a vine beside a spring in Leaf Storm.']
]
let slide = 0
let wide = true
const image = document.querySelector('#scene')
const switches = document.querySelectorAll('[data-view]')
function show() {
  const [title, narrowFile, wideFile, description] = frames[slide]
  image.src = 'media/' + (wide ? wideFile : narrowFile) + '.png'
  image.alt = description
  document.querySelector('#caption').textContent = title
  switches.forEach(button => button.setAttribute('aria-pressed', String((button.dataset.view === '169') === wide)))
}
function move(step) {
  slide = (slide + step + frames.length) % frames.length
  show()
}
document.querySelector('#prev').onclick = () => move(-1)
document.querySelector('#next').onclick = () => move(1)
switches.forEach(button => button.onclick = () => {
  wide = button.dataset.view === '169'
  show()
})
document.querySelectorAll('figcaption [hidden]').forEach(node => node.hidden = false)
function openSaveGuide() {
  if (location.hash === '#saves') document.querySelector('#saves').open = true
}
window.addEventListener('hashchange', openSaveGuide)
openSaveGuide()

document.querySelector('a[href="#saves"]').addEventListener('click', () => {
  document.querySelector('#saves').open = true
})
