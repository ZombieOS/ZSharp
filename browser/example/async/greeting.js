const button = document.getElementById('runButton');
const output = document.getElementById('result');

window.getGreeting = async function (name) {
  button.disabled = true;
  try {
    await new Promise(resolve => setTimeout(resolve, 350));
    if (!name.trim()) throw new Error('Enter a name.');
    return 'Hello, ' + name.trim() + '!';
  } finally {
    button.disabled = false;
  }
};

window.addEventListener('bzvm:ready', () => { button.disabled = false; });
window.addEventListener('bzvm:error', event => { output.textContent = event.detail; });
