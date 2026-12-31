const viewer = document.querySelector('.viewer')
const screenImage = viewer.querySelector('#scene')
const mobileScene = viewer.querySelector('#scene-mobile')
const defaultScene = screenImage.getAttribute('src')
const mobileDefaultScene = mobileScene.getAttribute('srcset')
const caption = viewer.querySelector('#caption')
const controls = viewer.querySelector('.selectors')
const selectors = [...controls.querySelectorAll('select')]
const expand = viewer.querySelector('#expand-view')
const tip = viewer.querySelector('.camera-tip')
const cameraTips = [
  'Adaptive eases the camera between the two DS screens.',
  'DS follows the original screen switch more closely.',
  'Center keeps Sonic near the middle of the view.'
]
const descriptions = {
  z11: 'Sonic running downhill towards a line of rings.',
  z21: 'Sonic jumping towards rings above a spring.',
  z31: 'Sonic running through sandstone ruins.',
  z41: 'Sonic at the top of a slope above the fairground.',
  z51: 'Sonic running through a steel corridor.',
  z61: 'Sonic grinding along a rail above the clouds.',
  z71: 'Sonic on a space station with the planet in the background.'
}

function showPreview() {
  const [stage, aspect, zoom, camera] = selectors.map(select => select.value)
  const key = [stage, aspect, zoom].join('-')
  const frame = captures[key][camera]
  const [name, ratio, scale, mode] = selectors.map(select => select.selectedOptions[0].text)
  const same = captures[key][0] === captures[key][1]
  tip.textContent = zoom === '192'
    ? 'At 1×, the three cameras line up here. Try a higher zoom.'
    : same && camera !== '2'
      ? 'Adaptive and DS match here. Switch to Center to compare.'
      : cameraTips[camera]
  tip.hidden = false
  screenImage.alt = name + ', Act 1. ' + descriptions[stage]
  const scene = 'media/views/' + key + '-' + frame + '.webp'
  if (screenImage.getAttribute('src') !== scene) {
    screenImage.src = scene
  }
  if (scene === defaultScene) {
    if (!mobileScene.hasAttribute('srcset')) mobileScene.srcset = mobileDefaultScene
  } else {
    mobileScene.removeAttribute('srcset')
  }
  caption.textContent = [name + ' Act 1', ratio, scale, mode].join(', ') + '. ' + tip.textContent
}

if (typeof captures !== 'undefined') {
  controls.hidden = false
  caption.className = 'sr'
  const previewKeys = ['stage', 'aspect', 'zoom', 'camera']
  const pageURL = new URL(location.href)
  selectors.forEach((select, index) => {
    const value = pageURL.searchParams.get(previewKeys[index])
    if ([...select.options].some(option => option.value === value)) {
      select.value = value
    }
  })
  controls.addEventListener('change', () => {
    showPreview()
    const previewURL = new URL(location.href)
    selectors.forEach((select, index) => {
      previewURL.searchParams.set(previewKeys[index], select.value)
    })
    history.replaceState(null, '', previewURL)
  })
  window.addEventListener('pageshow', showPreview)
  showPreview()
}
screenImage.addEventListener('error', () => {
  caption.textContent = 'Could not load this preview. Try another setting.'
})
if (document.fullscreenEnabled) {
  expand.hidden = false
  expand.onclick = () => document.fullscreenElement ? document.exitFullscreen() : viewer.requestFullscreen()
  viewer.addEventListener('fullscreenchange', () => {
    expand.title = document.fullscreenElement ? 'Exit fullscreen' : 'Fullscreen preview'
    expand.setAttribute('aria-label', expand.title)
  })
}

function openGuide(hash) {
  const target = document.getElementById(hash.slice(1))
  const guide = target?.matches('article') ? target.querySelector('details') : target
  if (guide?.matches('details')) guide.open = true
}

window.addEventListener('hashchange', () => openGuide(location.hash))
document.querySelectorAll('a[href^="#"]').forEach(link => {
  link.addEventListener('click', () => openGuide(link.hash))
})
openGuide(location.hash)

const chooser = document.querySelector('.chooser')
function compareScene(active) {
  for (const button of chooser.querySelectorAll('button')) {
    const selected = button === active
    button.setAttribute('aria-pressed', String(selected))
    document.getElementById(button.getAttribute('aria-controls')).hidden = !selected
  }
}
chooser.addEventListener('click', event => {
  if (event.target.matches('button')) compareScene(event.target)
})
compareScene(chooser.querySelector('button'))
chooser.hidden = false
const setupImage = document.getElementById('setup-image')
if (setupImage?.showModal) {
  const image = new Image()
  const picture = setupImage.querySelector('.picture')
  const zoom = setupImage.querySelector('.zoom')
  function setZoom(active) {
    picture.classList.toggle('magnified', active)
    zoom.textContent = active ? 'Fit image' : 'Zoom in'
    picture.scrollTo(0, 0)
  }
  zoom.onclick = image.onclick = () => setZoom(!picture.classList.contains('magnified'))
  document.querySelectorAll('.guide a').forEach(link => {
    link.addEventListener('click', event => {
      if (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return
      event.preventDefault()
      image.alt = link.querySelector('img').alt
      image.src = link.href
      picture.append(image)
      setZoom(false)
      setupImage.showModal()
    })
  })
  setupImage.addEventListener('click', event => {
    if (event.target === setupImage || event.target.matches('.close')) setupImage.close()
  })
}
